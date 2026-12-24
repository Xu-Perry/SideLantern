#import "SLGravityOrientationMonitor.h"
#include <math.h>

#if TARGET_OS_IPHONE && !TARGET_OS_TV
#import <CoreMotion/CoreMotion.h>
#import <QuartzCore/QuartzCore.h>
#endif

NSString * const kSLGravityAutoRotateDefaultsKey = @"SideLantern.Stream.GravityAutoRotate";
const double kSLGravityFlatZDeadzone = 0.75;
const NSTimeInterval kSLGravityOrientationDebounceSeconds = 0.45;

static const double kSLGravityDominantAxisThreshold = 0.65;
static const double kSLGravitySecondaryAxisLimit = 0.45;

BOOL SLGravityAutoRotateLoadPreference(NSUserDefaults * _Nullable defaults) {
    NSUserDefaults *store = defaults ?: NSUserDefaults.standardUserDefaults;
    if ([store objectForKey:kSLGravityAutoRotateDefaultsKey] == nil) {
        return YES;
    }
    return [store boolForKey:kSLGravityAutoRotateDefaultsKey];
}

void SLGravityAutoRotateSavePreference(BOOL enabled, NSUserDefaults * _Nullable defaults) {
    NSUserDefaults *store = defaults ?: NSUserDefaults.standardUserDefaults;
    [store setBool:enabled forKey:kSLGravityAutoRotateDefaultsKey];
}

UIInterfaceOrientation SLGravityTargetOrientationForAcceleration(double x,
                                                                 double y,
                                                                 double z,
                                                                 UIInterfaceOrientation current) {
    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) {
        return current;
    }

    // Flat-on-table / lying-face-up deadzone: preserve current orientation.
    if (fabs(z) > kSLGravityFlatZDeadzone) {
        return current;
    }

    // Landscape with hysteresis:
    // - Rotating 90 deg CCW (top/camera left, home bar right) => gravity along -X => UIInterfaceOrientationLandscapeRight.
    // - Rotating 90 deg CW  (top/camera right, home bar left) => gravity along +X => UIInterfaceOrientationLandscapeLeft.
    if (fabs(x) > kSLGravityDominantAxisThreshold && fabs(y) < kSLGravitySecondaryAxisLimit) {
        return (x < 0.0) ? UIInterfaceOrientationLandscapeRight : UIInterfaceOrientationLandscapeLeft;
    }

    // Portrait upright with hysteresis (ignore upside-down y > +0.65 on notched iPhones).
    if (y < -kSLGravityDominantAxisThreshold && fabs(x) < kSLGravitySecondaryAxisLimit) {
        return UIInterfaceOrientationPortrait;
    }

    return current;
}

#if TARGET_OS_IPHONE && !TARGET_OS_TV

static UIInterfaceOrientationMask SLMaskForInterfaceOrientation(UIInterfaceOrientation orientation) {
    switch (orientation) {
        case UIInterfaceOrientationPortrait:
            return UIInterfaceOrientationMaskPortrait;
        case UIInterfaceOrientationLandscapeLeft:
            return UIInterfaceOrientationMaskLandscapeLeft;
        case UIInterfaceOrientationLandscapeRight:
            return UIInterfaceOrientationMaskLandscapeRight;
        case UIInterfaceOrientationPortraitUpsideDown:
            return UIInterfaceOrientationMaskPortraitUpsideDown;
        case UIInterfaceOrientationUnknown:
            return UIInterfaceOrientationMaskAllButUpsideDown;
    }
}

@implementation SLGravityOrientationMonitor {
    CMMotionManager *_motionManager;
    BOOL _monitoring;
    UIInterfaceOrientation _currentOrientation;
    UIInterfaceOrientation _candidateOrientation;
    NSTimeInterval _candidateSince;
    UIInterfaceOrientation _lastSteadyGravityOrientation;
    UIInterfaceOrientation _manualOverrideSuppressedGravity;
    BOOL _awaitingInitialManualGravityCapture;
}

- (instancetype)init {
    if ((self = [super init])) {
        _motionManager = [[CMMotionManager alloc] init];
        _motionManager.accelerometerUpdateInterval = 0.1; // 10 Hz low-power polling
        _currentOrientation = UIInterfaceOrientationUnknown;
        _candidateOrientation = UIInterfaceOrientationUnknown;
        _lastSteadyGravityOrientation = UIInterfaceOrientationUnknown;
        _manualOverrideSuppressedGravity = UIInterfaceOrientationUnknown;
    }
    return self;
}

- (BOOL)isMonitoring {
    return _monitoring;
}

- (void)startWithCurrentOrientation:(UIInterfaceOrientation)currentOrientation {
    if (currentOrientation != UIInterfaceOrientationUnknown) {
        _currentOrientation = currentOrientation;
    }
    if (_monitoring) {
        return;
    }
    if (!_motionManager.accelerometerAvailable) {
        return;
    }

    _monitoring = YES;
    _candidateOrientation = UIInterfaceOrientationUnknown;
    _candidateSince = 0.0;
    _motionManager.accelerometerUpdateInterval = 0.1;

    __weak typeof(self) weakSelf = self;
    [_motionManager startAccelerometerUpdatesToQueue:NSOperationQueue.mainQueue
                                         withHandler:^(CMAccelerometerData * _Nullable accelerometerData, NSError * _Nullable error) {
        SLGravityOrientationMonitor *strongSelf = weakSelf;
        if (strongSelf == nil || !strongSelf->_monitoring || error != nil || accelerometerData == nil) {
            return;
        }
        [strongSelf handleAcceleration:accelerometerData.acceleration atTimestamp:CACurrentMediaTime()];
    }];
}

- (void)stop {
    if (!_monitoring && !_motionManager.accelerometerActive) {
        return;
    }
    _monitoring = NO;
    _candidateOrientation = UIInterfaceOrientationUnknown;
    _candidateSince = 0.0;
    [_motionManager stopAccelerometerUpdates];
}

- (void)notifyManualOrientationApplied:(UIInterfaceOrientation)manualOrientation {
    if (manualOrientation == UIInterfaceOrientationUnknown) {
        return;
    }
    _currentOrientation = manualOrientation;
    _candidateOrientation = UIInterfaceOrientationUnknown;
    _candidateSince = 0.0;

    if (_lastSteadyGravityOrientation != UIInterfaceOrientationUnknown &&
        _lastSteadyGravityOrientation != manualOrientation) {
        _manualOverrideSuppressedGravity = _lastSteadyGravityOrientation;
        _awaitingInitialManualGravityCapture = NO;
    } else {
        _manualOverrideSuppressedGravity = UIInterfaceOrientationUnknown;
        _awaitingInitialManualGravityCapture = YES;
    }
}

- (void)handleAcceleration:(CMAcceleration)accel atTimestamp:(NSTimeInterval)now {
    UIInterfaceOrientation detected = SLGravityTargetOrientationForAcceleration(accel.x,
                                                                                accel.y,
                                                                                accel.z,
                                                                                _currentOrientation);
    if (detected == UIInterfaceOrientationUnknown) {
        return;
    }

    if (detected != _candidateOrientation) {
        _candidateOrientation = detected;
        _candidateSince = now;
        return;
    }

    if ((now - _candidateSince) < kSLGravityOrientationDebounceSeconds) {
        return;
    }

    _lastSteadyGravityOrientation = detected;

    if (_awaitingInitialManualGravityCapture) {
        _awaitingInitialManualGravityCapture = NO;
        if (detected != _currentOrientation) {
            _manualOverrideSuppressedGravity = detected;
            return;
        }
    }

    if (_manualOverrideSuppressedGravity != UIInterfaceOrientationUnknown) {
        if (detected == _manualOverrideSuppressedGravity) {
            return;
        }
        // Device physically rotated to a different orientation: lift manual suppression.
        _manualOverrideSuppressedGravity = UIInterfaceOrientationUnknown;
    }

    if (detected != _currentOrientation) {
        _currentOrientation = detected;
        void (^callback)(UIInterfaceOrientation, UIInterfaceOrientationMask) = self.onDetectedOrientationChanged;
        if (callback != nil) {
            callback(detected, SLMaskForInterfaceOrientation(detected));
        }
    }
}

- (void)dealloc {
    [_motionManager stopAccelerometerUpdates];
}

@end

#endif
