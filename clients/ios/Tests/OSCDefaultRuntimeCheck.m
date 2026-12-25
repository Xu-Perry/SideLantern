#import <UIKit/UIKit.h>
#import <unistd.h>

// Loaded into the simulator's Debug app to exercise the production
// DataManager/TemporarySettings CoreData default and persistence path.

@protocol OSCDefaultDataManager <NSObject>
- (id)getSettings;
- (void)updateUniqueId:(NSString *)uniqueId;
- (void)saveLiveControls:(NSNumber *)controls statistics:(NSNumber *)statistics;
- (void)saveVideoWidth:(NSNumber *)width height:(NSNumber *)height framerate:(NSNumber *)framerate bitrate:(NSNumber *)bitrate;
@end

@protocol OSCDefaultTemporarySettings <NSObject>
- (id)initFromSettings:(id)settings;
@end

static void Require(BOOL condition, NSString *message) {
    if (!condition) {
        @throw [NSException exceptionWithName:@"OSCDefaultCheckFailed" reason:message userInfo:nil];
    }
}

static void OnMain(void (^action)(void)) {
    __block NSException *failure = nil;
    dispatch_sync(dispatch_get_main_queue(), ^{
        @try {
            action();
        } @catch (NSException *exception) {
            failure = exception;
        }
    });
    if (failure != nil) {
        @throw failure;
    }
}

static NSInteger OSCLevel(id settings) {
    NSNumber *value = [settings valueForKey:@"onscreenControls"];
    Require(value != nil, @"onscreenControls must not be nil");
    return value.integerValue;
}

static void Check(void) {
    Class dataManagerClass = NSClassFromString(@"DataManager");
    Class tempSettingsClass = NSClassFromString(@"TemporarySettings");
    Require(dataManagerClass != Nil && tempSettingsClass != Nil,
            @"Production DataManager/TemporarySettings classes are missing");

    // 1. A fresh install (no persisted Settings row) must default to Off (0),
    //    not the CoreData model's Auto (1) attribute default.
    OnMain(^{
        id<OSCDefaultDataManager> data = [dataManagerClass new];
        id fresh = [data getSettings];
        Require(OSCLevel(fresh) == 0,
                [NSString stringWithFormat:@"Fresh-install onscreenControls default must be Off (0), got %ld",
                 (long)OSCLevel(fresh)]);
    });

    // A nil onscreenControls fallback in TemporarySettings must also resolve to Off.
    OnMain(^{
        id fallback = [(id<OSCDefaultTemporarySettings>)[tempSettingsClass alloc] initFromSettings:nil];
        Require(OSCLevel(fallback) == 0,
                [NSString stringWithFormat:@"TemporarySettings nil onscreenControls fallback must be Off (0), got %ld",
                 (long)OSCLevel(fallback)]);
    });

    // 2. Saving another setting on a fresh install must persist the Off default.
    OnMain(^{
        id<OSCDefaultDataManager> data = [dataManagerClass new];
        // Normal app startup assigns the required Settings.uniqueId before
        // any user setting is persisted.
        [data updateUniqueId:@"osc-default-check"];
        [data saveVideoWidth:@1280 height:@720 framerate:@60 bitrate:@10000];
        id persisted = [[dataManagerClass new] getSettings];
        Require(OSCLevel(persisted) == 0,
                @"Fresh-install Off default was not preserved after saving other settings");
    });

    // 3. Existing persisted non-Off values (Auto=1, Simple=2, Full=3 and the
    //    internal Auto controller levels 4-6) must be returned untouched.
    NSArray<NSNumber *> *levels = @[@1, @2, @3, @4, @5, @6];
    for (NSNumber *level in levels) {
        OnMain(^{
            id<OSCDefaultDataManager> writer = [dataManagerClass new];
            [writer saveLiveControls:level statistics:nil];

            id<OSCDefaultDataManager> reader = [dataManagerClass new];
            id saved = [reader getSettings];
            Require(OSCLevel(saved) == level.integerValue,
                    [NSString stringWithFormat:@"Existing onscreenControls value %@ was not preserved",
                     level]);

            // Unrelated settings writes must not reset an existing saved choice.
            [reader saveVideoWidth:@1920 height:@1080 framerate:@60 bitrate:@20000];
            id savedAfterOtherSave = [[dataManagerClass new] getSettings];
            Require(OSCLevel(savedAfterOtherSave) == level.integerValue,
                    [NSString stringWithFormat:@"Existing onscreenControls value %@ was clobbered by another settings save",
                     level]);
        });
    }

    // 4. Enabling the virtual gamepad (radial hub / settings) persists Full.
    OnMain(^{
        id<OSCDefaultDataManager> data = [dataManagerClass new];
        [data saveLiveControls:@3 statistics:nil];
        id persisted = [[dataManagerClass new] getSettings];
        Require(OSCLevel(persisted) == 3,
                @"Enabling the virtual gamepad did not persist Full (3)");
    });

    puts("OSC default runtime checks passed: fresh install defaults Off, nil fallback defaults Off, and existing non-Off values persist untouched.");
}

__attribute__((constructor)) static void StartOSCDefaultRuntimeCheck(void) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @try {
            Check();
            fflush(stdout);
            _exit(0);
        } @catch (NSException *exception) {
            fprintf(stderr, "OSCDefaultRuntimeCheck failed: %s\n", exception.description.UTF8String);
            fflush(stderr);
            _exit(1);
        }
    });
}
