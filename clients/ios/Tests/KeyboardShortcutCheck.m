#import <Foundation/Foundation.h>
#import "KeyboardShortcut.h"
#import "SLLanguageManager.h"

static void Require(BOOL value, NSString *message) { if (!value) { fprintf(stderr, "%s\n", message.UTF8String); exit(1); } }

static NSArray<NSString *> *ExtractFormatSpecifiers(NSString *format) {
    NSError *error = nil;
    NSRegularExpression *regex = [NSRegularExpression regularExpressionWithPattern:@"%%|%[-+ #0]*[0-9]*(?:\\.[0-9]+)?(?:hh|h|ll|l|q|L|z|t|j)?[@dDuUxXoOfeEgGcCsSpaA]"
                                                                           options:0
                                                                             error:&error];
    Require(regex != nil && error == nil, [NSString stringWithFormat:@"Regex compile failed: %@", error]);
    NSMutableArray<NSString *> *tokens = [NSMutableArray array];
    for (NSTextCheckingResult *match in [regex matchesInString:format options:0 range:NSMakeRange(0, format.length)]) {
        [tokens addObject:[format substringWithRange:match.range]];
    }
    return tokens;
}

static NSString *CreateShortcutLocalizationBundle(NSString *iosRoot) {
    NSFileManager *fm = NSFileManager.defaultManager;
    NSString *bundlePath = [NSTemporaryDirectory() stringByAppendingPathComponent:
                            [NSString stringWithFormat:@"SLKeyboardShortcutsTest-%@.bundle", NSUUID.UUID.UUIDString]];
    NSString *enDir = [bundlePath stringByAppendingPathComponent:@"en.lproj"];
    NSString *zhDir = [bundlePath stringByAppendingPathComponent:@"zh-Hans.lproj"];
    NSError *error = nil;
    Require([fm createDirectoryAtPath:enDir withIntermediateDirectories:YES attributes:nil error:&error] &&
            [fm createDirectoryAtPath:zhDir withIntermediateDirectories:YES attributes:nil error:&error],
            [NSString stringWithFormat:@"Could not create localization bundle: %@", error]);
    NSString *sourceEn = [iosRoot stringByAppendingPathComponent:@"Limelight/en.lproj/KeyboardShortcuts.strings"];
    NSString *sourceZh = [iosRoot stringByAppendingPathComponent:@"Limelight/zh-Hans.lproj/KeyboardShortcuts.strings"];
    Require([fm copyItemAtPath:sourceEn toPath:[enDir stringByAppendingPathComponent:@"KeyboardShortcuts.strings"] error:&error] &&
            [fm copyItemAtPath:sourceZh toPath:[zhDir stringByAppendingPathComponent:@"KeyboardShortcuts.strings"] error:&error],
            [NSString stringWithFormat:@"Could not copy localization resources: %@", error]);
    NSDictionary *info = @{
        @"CFBundleIdentifier": @"com.sidelantern.test.keyboard-shortcuts",
        @"CFBundleName": @"SLShortcutTest",
        @"CFBundleDevelopmentRegion": @"en",
        @"CFBundlePackageType": @"BNDL",
    };
    Require([info writeToFile:[bundlePath stringByAppendingPathComponent:@"Info.plist"] atomically:YES],
            @"Could not write test bundle Info.plist");
    return bundlePath;
}

static void CheckLocalization(NSString *iosRoot) {
    NSString *enPath = [iosRoot stringByAppendingPathComponent:@"Limelight/en.lproj/KeyboardShortcuts.strings"];
    NSString *zhPath = [iosRoot stringByAppendingPathComponent:@"Limelight/zh-Hans.lproj/KeyboardShortcuts.strings"];
    NSDictionary<NSString *, NSString *> *enStrings = [NSDictionary dictionaryWithContentsOfFile:enPath];
    NSDictionary<NSString *, NSString *> *zhStrings = [NSDictionary dictionaryWithContentsOfFile:zhPath];
    Require(enStrings != nil && zhStrings != nil, @"Could not parse KeyboardShortcuts.strings");
    Require([[enStrings.allKeys sortedArrayUsingSelector:@selector(compare:)] isEqualToArray:
            [zhStrings.allKeys sortedArrayUsingSelector:@selector(compare:)]],
            @"KeyboardShortcuts.strings key sets differ between en and zh-Hans");

    NSArray<NSString *> *requiredKeys = @[
        @"keyboard.hide", @"keyboard.mode.compose", @"keyboard.mode.direct",
        @"compose.placeholder", @"compose.clear", @"compose.send", @"compose.auto_submit",
        @"shortcut.copy", @"shortcut.paste", @"shortcut.cut", @"shortcut.undo",
        @"shortcut.select_all", @"shortcut.switch_app", @"shortcut.show_desktop",
        @"shortcut.task_manager", @"shortcut.force_quit",
        @"list.add", @"list.common", @"list.custom", @"list.empty", @"list.manage",
        @"editor.new", @"editor.edit", @"editor.cancel", @"editor.save", @"editor.delete",
        @"editor.name", @"editor.name_placeholder", @"editor.modifiers", @"editor.key",
        @"editor.name_too_long",
    ];
    for (NSString *key in requiredKeys) {
        Require(enStrings[key].length > 0 && zhStrings[key].length > 0,
                [NSString stringWithFormat:@"Missing shortcut localization key: %@", key]);
    }

    NSRegularExpression *han = [NSRegularExpression regularExpressionWithPattern:@"[\\u4e00-\\u9fff]" options:0 error:nil];
    Require(han != nil, @"Chinese character regex could not be compiled");
    Require([han firstMatchInString:zhStrings[@"shortcut.copy"] options:0 range:NSMakeRange(0, [zhStrings[@"shortcut.copy"] length])] != nil,
            @"Chinese character regex did not match Chinese shortcut value");
    for (NSString *key in enStrings) {
        NSString *enValue = enStrings[key];
        NSString *zhValue = zhStrings[key];
        Require([enValue isKindOfClass:NSString.class] && enValue.length > 0 &&
                [zhValue isKindOfClass:NSString.class] && zhValue.length > 0,
                [NSString stringWithFormat:@"Empty shortcut localization value for key: %@", key]);
        Require([han firstMatchInString:enValue options:0 range:NSMakeRange(0, enValue.length)] == nil,
                [NSString stringWithFormat:@"Residual Chinese in en shortcut value for %@: %@", key, enValue]);
        Require([ExtractFormatSpecifiers(enValue) isEqualToArray:ExtractFormatSpecifiers(zhValue)],
                [NSString stringWithFormat:@"Format specifier mismatch for shortcut key: %@", key]);
    }

    NSString *bundlePath = CreateShortcutLocalizationBundle(iosRoot);
    NSString *suite = [@"com.sidelantern.keyboard-shortcut-i18n-check." stringByAppendingString:NSUUID.UUID.UUIDString];
    NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suite];
    @try {
        NSBundle *testBundle = [NSBundle bundleWithPath:bundlePath];
        Require(testBundle != nil, @"Could not load test localization bundle");
        SLLanguageManager *manager = [[SLLanguageManager alloc] initWithUserDefaults:defaults baseBundle:testBundle];
        [manager installBundleOverride];

        [manager setSelectedLanguageCode:@"en"];
        for (NSString *key in enStrings) {
            NSString *value = [testBundle localizedStringForKey:key value:nil table:@"KeyboardShortcuts"];
            Require([value isEqualToString:enStrings[key]],
                    [NSString stringWithFormat:@"English lookup mismatch for %@: %@", key, value]);
            Require([han firstMatchInString:value options:0 range:NSMakeRange(0, value.length)] == nil,
                    [NSString stringWithFormat:@"English locale rendered Chinese for %@: %@", key, value]);
        }

        [manager setSelectedLanguageCode:@"zh-Hans"];
        for (NSString *key in zhStrings) {
            NSString *value = [testBundle localizedStringForKey:key value:nil table:@"KeyboardShortcuts"];
            Require([value isEqualToString:zhStrings[key]],
                    [NSString stringWithFormat:@"Chinese lookup mismatch for %@: %@", key, value]);
        }
    } @finally {
        [defaults removePersistentDomainForName:suite];
        [NSFileManager.defaultManager removeItemAtPath:bundlePath error:nil];
    }
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc > 1) {
            CheckLocalization([NSString stringWithUTF8String:argv[1]]);
        }
        KeyboardShortcut *taskManager = [[KeyboardShortcut alloc] initWithIdentifier:@"task-manager" name:@"任务管理器"
            keyCode:0x1B modifiers:KeyboardShortcutControl | KeyboardShortcutShift];
        Require([taskManager.combination isEqualToString:@"Ctrl+Shift+Esc"], @"Combination label is incorrect");
        NSArray *expectedCodes = @[@0x80A2, @0x80A0, @0x801B, @0x801B, @0x80A0, @0x80A2];
        NSArray *expectedModifiers = @[@2, @3, @3, @3, @2, @0];
        NSArray *events = taskManager.keyEvents;
        Require(events.count == 6, @"Multi-modifier shortcut lost a key event");
        for (NSUInteger index = 0; index < events.count; index++) {
            Require([events[index][@"keyCode"] isEqual:expectedCodes[index]], @"Shortcut press/release order is incorrect");
            Require([events[index][@"modifiers"] isEqual:expectedModifiers[index]], @"Modifier state was not restored");
            Require([events[index][@"down"] boolValue] == (index < 3), @"Shortcut key action is incorrect");
        }
        for (NSUInteger flags = 0; flags < 16; flags++) {
            KeyboardShortcut *shortcut = [[KeyboardShortcut alloc] initWithIdentifier:@"balanced" name:@"" keyCode:'X' modifiers:flags];
            NSMutableSet *held = [NSMutableSet set];
            for (NSDictionary *event in shortcut.keyEvents) {
                if ([event[@"down"] boolValue]) {
                    Require(![held containsObject:event[@"keyCode"]], @"A shortcut pressed a key twice");
                    [held addObject:event[@"keyCode"]];
                } else {
                    Require([held containsObject:event[@"keyCode"]], @"A shortcut released an unpressed key");
                    [held removeObject:event[@"keyCode"]];
                }
            }
            Require(held.count == 0 && [shortcut.keyEvents.lastObject[@"modifiers"] integerValue] == 0, @"A shortcut left a key or modifier held");
        }
        Require([KeyboardShortcut titleForKeyCode:0x87] != nil, @"F24 is not supported");
        Require([[KeyboardShortcut alloc] initWithIdentifier:@"invalid" name:@"Bad" keyCode:0xFF modifiers:0] == nil, @"Unsupported key was accepted");
        NSString *suite = [@"com.sidelantern.keyboard-shortcut-check." stringByAppendingString:NSUUID.UUID.UUIDString];
        NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suite];
        @try {
            KeyboardShortcutStore *store = [[KeyboardShortcutStore alloc] initWithDefaults:defaults];
            Require(store.customShortcuts.count == 0 && store.allShortcuts.count == 8, @"Initial shortcuts are incorrect");
            [store saveShortcut:taskManager];
            KeyboardShortcutStore *reopened = [[KeyboardShortcutStore alloc] initWithDefaults:[[NSUserDefaults alloc] initWithSuiteName:suite]];
            Require(reopened.customShortcuts.count == 1 && [reopened.customShortcuts.firstObject.name isEqualToString:@"任务管理器"], @"Saved shortcut did not reload");
            KeyboardShortcut *edited = [[KeyboardShortcut alloc] initWithIdentifier:taskManager.identifier name:@"桌面" keyCode:'D' modifiers:KeyboardShortcutWindows];
            [store saveShortcut:edited];
            Require(store.customShortcuts.count == 1 && [store.customShortcuts.firstObject.combination isEqualToString:@"Win+D"], @"Editing duplicated or lost a shortcut");
            NSDictionary *badKey = @{@"identifier":@"bad", @"name":@"bad", @"keyCode":@65537, @"modifiers":@0};
            NSDictionary *badModifiers = @{@"identifier":@"bad-modifiers", @"name":@"bad", @"keyCode":@65, @"modifiers":@16};
            [defaults setObject:@[edited.dictionaryRepresentation, edited.dictionaryRepresentation, badKey, badModifiers, @"invalid"] forKey:@"SideLantern.KeyboardShortcuts.v1"];
            Require(store.customShortcuts.count == 1, @"Corrupt or duplicate saved data was accepted");
            [store removeShortcutWithIdentifier:edited.identifier];
            Require(store.customShortcuts.count == 0, @"Shortcut deletion did not persist");
        } @finally { [defaults removePersistentDomainForName:suite]; }
        puts("Keyboard shortcut checks passed: balanced events, modifier order, F24, save/reload/edit/delete, corrupt records, duplicate records, and en/zh-Hans shortcut localization completeness without residual Chinese in English.");
    }
    return 0;
}
