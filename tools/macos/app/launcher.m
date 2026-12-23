// K2XPC's app on macOS: the window the player sees first (docs/MACOS.md, "The app"). The macOS counterpart of launcher.cpp, plainer:
// the player picks the folder that holds their game, the window shows what was found, BUILD GAME builds it once on this Mac
// (k2xpc_mac.py, beside this app's tools), and PLAY opens the game app that build made in ~/Library/Application Support/K2XPC.
// Built by tools/macos/make_app.sh with Apple's clang: clang -fobjc-arc -framework Cocoa launcher.m
#import <Cocoa/Cocoa.h>

@interface Launcher : NSObject <NSApplicationDelegate, NSWindowDelegate>
@end

@implementation Launcher {
    NSWindow* win; NSTextField *folderText, *found, *stage; NSProgressIndicator* bar; NSButton *chooseButton, *mainButton, *savesButton;
    NSTask* task; NSDictionary* state; NSString* folder; NSString* lastError; BOOL busy; NSTimer* waitForTools;
}

static NSString* script(void) { return [[NSBundle mainBundle] pathForResource:@"k2xpc_mac" ofType:@"py" inDirectory:@"tools"]; }
static NSTextField* label(NSString* s, CGFloat size, BOOL bold) {
    NSTextField* t = [NSTextField wrappingLabelWithString:s]; t.font = bold ? [NSFont boldSystemFontOfSize:size] : [NSFont systemFontOfSize:size]; return t;
}

- (void)applicationDidFinishLaunching:(NSNotification*)n {
    NSMenu* bar_ = [NSMenu new]; NSMenuItem* appItem = [NSMenuItem new]; [bar_ addItem:appItem];
    NSMenu* appMenu = [NSMenu new]; [appMenu addItemWithTitle:@"Quit K2XPC" action:@selector(terminate:) keyEquivalent:@"q"]; appItem.submenu = appMenu; NSApp.mainMenu = bar_;

    win = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 640, 430) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable backing:NSBackingStoreBuffered defer:NO];
    win.title = @"K2XPC"; win.delegate = self; NSView* v = win.contentView;
    NSTextField* title = label(@"K2XPC", 26, YES); title.frame = NSMakeRect(24, 372, 592, 34); [v addSubview:title];
    NSTextField* sub = label(@"Killzone 2 on your Mac, built from your own copy of the game. K2XPC contains nothing of the game: it needs the disc, update 1.29 with its EBOOT decrypted to EBOOT.elf, and update 1.28's data, in one folder (in folders of any name).", 12, NO);
    sub.textColor = NSColor.secondaryLabelColor; sub.frame = NSMakeRect(24, 318, 592, 50); [v addSubview:sub];

    NSTextField* fl = label(@"Game folder", 12, YES); fl.frame = NSMakeRect(24, 288, 100, 18); [v addSubview:fl];
    folderText = [NSTextField labelWithString:@"none chosen yet"]; folderText.lineBreakMode = NSLineBreakByTruncatingMiddle; folderText.frame = NSMakeRect(124, 288, 362, 18); [v addSubview:folderText];
    chooseButton = [NSButton buttonWithTitle:@"Choose…" target:self action:@selector(choose:)]; chooseButton.frame = NSMakeRect(496, 280, 120, 32); [v addSubview:chooseButton];

    found = label(@"", 13, NO); found.frame = NSMakeRect(24, 120, 592, 152); found.selectable = YES; [v addSubview:found];
    stage = label(@"", 12, NO); stage.textColor = NSColor.secondaryLabelColor; stage.frame = NSMakeRect(24, 88, 592, 18); [v addSubview:stage];
    bar = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(24, 68, 592, 16)]; bar.style = NSProgressIndicatorStyleBar; bar.indeterminate = NO; bar.minValue = 0; bar.maxValue = 1; bar.hidden = YES; [v addSubview:bar];

    savesButton = [NSButton buttonWithTitle:@"Open Saves Folder" target:self action:@selector(saves:)]; savesButton.frame = NSMakeRect(18, 14, 170, 32); [v addSubview:savesButton];
    mainButton = [NSButton buttonWithTitle:@"Play" target:self action:@selector(go:)]; mainButton.frame = NSMakeRect(446, 14, 176, 32); mainButton.keyEquivalent = @"\r"; [v addSubview:mainButton];

    [win center]; [win makeKeyAndOrderFront:nil]; [NSApp activateIgnoringOtherApps:YES];
    folder = [NSUserDefaults.standardUserDefaults stringForKey:@"gameFolder"];
    [self refresh];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)a { return YES; }
- (void)applicationWillTerminate:(NSNotification*)n { if (task.running) [task terminate]; }

// ---- k2xpc_mac.py
- (void)python:(NSArray*)args done:(void (^)(NSDictionary*))done {
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSTask* t = [NSTask new]; t.executableURL = [NSURL fileURLWithPath:@"/usr/bin/python3"];
        t.arguments = [@[ @"-E", @"-s", script() ] arrayByAddingObjectsFromArray:args]; NSPipe* out = [NSPipe pipe]; t.standardOutput = out; t.standardError = [NSFileHandle fileHandleWithNullDevice];
        NSDictionary* r = nil; NSError* e = nil;
        if ([t launchAndReturnError:&e]) { NSData* d = [out.fileHandleForReading readDataToEndOfFile]; [t waitUntilExit]; r = [NSJSONSerialization JSONObjectWithData:d options:0 error:nil]; }
        dispatch_async(dispatch_get_main_queue(), ^{ done([r isKindOfClass:NSDictionary.class] ? r : nil); });
    });
}
- (BOOL)pythonThere {   // /usr/bin/python3 is a stand-in that asks for the Command Line Tools when they are missing
    NSTask* t = [NSTask new]; t.executableURL = [NSURL fileURLWithPath:@"/usr/bin/xcode-select"]; t.arguments = @[ @"-p" ];
    t.standardOutput = t.standardError = [NSFileHandle fileHandleWithNullDevice]; if (![t launchAndReturnError:nil]) return NO; [t waitUntilExit]; return t.terminationStatus == 0;
}

- (void)refresh {
    if (busy) return;
    folderText.stringValue = folder ?: @"none chosen yet"; folderText.toolTip = folder;
    if (![self pythonThere]) { state = nil; [self show:@"⚠︎  Apple's Command Line Tools are needed, once: K2XPC builds the game on this Mac with them (about 1 GB from Apple)."]; return; }
    if (!folder) { state = nil; [self show:@"Choose the folder that holds your copy of Killzone 2: the disc (the folder with PS3_GAME), update 1.29 with USRDIR/EBOOT.elf, and update 1.28's data."]; return; }
    [self show:@"Looking through the folder…"]; mainButton.enabled = NO;
    [self python:@[ @"state", folder ] done:^(NSDictionary* s) { self->state = s; [self show:nil]; }];
}
- (void)show:(NSString*)text {
    NSDictionary* s = state; NSMutableString* m = [NSMutableString new];
    if (text) [m appendString:text];
    else if (!s) [m appendString:@"The folder could not be looked through."];
    else {
        NSString* disc = s[@"disc"] != NSNull.null ? s[@"disc"] : nil, *region = s[@"region"] != NSNull.null ? s[@"region"] : nil;
        [m appendFormat:@"%@  Disc: %@\n", disc ? @"✓" : @"✗", disc ? [NSString stringWithFormat:@"%@%@", s[@"title_id"], region ? [NSString stringWithFormat:@" (%@)", region] : @""] : @"not found"];
        [m appendFormat:@"%@  Update 1.29: %@\n", [s[@"eboot_state"] isEqual:@"ok"] ? @"✓" : @"✗", [s[@"eboot_state"] isEqual:@"ok"] ? @"EBOOT.elf, the right one" : @"see below"];
        [m appendFormat:@"%@  Update 1.28's data\n", s[@"data_folder"] != NSNull.null ? @"✓" : @"✗"];
        NSArray* packs = [s[@"packs"] allKeys]; if (packs.count) [m appendFormat:@"✓  Map packs: %@\n", [[packs sortedArrayUsingSelector:@selector(compare:)] componentsJoinedByString:@", "]];
        [m appendFormat:@"%@  Apple's Command Line Tools\n", [s[@"tools"] boolValue] ? @"✓" : @"✗"];
        for (NSString* p in s[@"problems"]) [m appendFormat:@"\n%@", p];
        if (![s[@"problems"] count]) [m appendString:[s[@"built"] boolValue] ? @"\nReady: the game is built for this Mac." : @"\nThe game is built once, on this Mac: a few minutes on a fast Mac, longer on older ones. Then PLAY."];
    }
    found.stringValue = m;
    mainButton.enabled = YES; chooseButton.enabled = YES;
    if (![self pythonThere]) mainButton.title = @"Install Tools…";
    else if (!folder) mainButton.title = @"Choose Folder…";
    else if (!s || [s[@"problems"] count]) mainButton.title = @"Look Again";
    else if (![s[@"tools"] boolValue]) mainButton.title = @"Install Tools…";
    else mainButton.title = [s[@"built"] boolValue] ? @"Play" : @"Build Game";
}

// ---- actions
- (void)choose:(id)sender {
    NSOpenPanel* p = [NSOpenPanel openPanel]; p.canChooseDirectories = YES; p.canChooseFiles = NO; p.prompt = @"Choose";
    p.message = @"The folder that holds your Killzone 2: the disc, update 1.29 and update 1.28's data, in folders of any name.";
    if (folder) p.directoryURL = [NSURL fileURLWithPath:folder];
    [p beginSheetModalForWindow:win completionHandler:^(NSModalResponse r) {
        if (r != NSModalResponseOK) return; self->folder = p.URL.path; [NSUserDefaults.standardUserDefaults setObject:self->folder forKey:@"gameFolder"]; [self refresh];
    }];
}
- (void)saves:(id)sender {
    NSString* d = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support/K2XPC/userdata"];
    [NSFileManager.defaultManager createDirectoryAtPath:d withIntermediateDirectories:YES attributes:nil error:nil]; [NSWorkspace.sharedWorkspace openURL:[NSURL fileURLWithPath:d]];
}
- (void)go:(id)sender {
    NSString* t = mainButton.title;
    if ([t isEqual:@"Cancel"]) { [task terminate]; return; }
    if ([t isEqual:@"Install Tools…"]) { [self installTools]; return; }
    if ([t isEqual:@"Choose Folder…"]) { [self choose:nil]; return; }
    if ([t isEqual:@"Look Again"]) { [self refresh]; return; }
    if ([t isEqual:@"Build Game"]) { [self build]; return; }
    if ([t isEqual:@"Play"]) [self play];
}
- (void)installTools {
    NSTask* t = [NSTask new]; t.executableURL = [NSURL fileURLWithPath:@"/usr/bin/xcode-select"]; t.arguments = @[ @"--install" ]; [t launchAndReturnError:nil];
    [self show:@"Apple's installer has opened: install the Command Line Tools there. This window carries on when they are in place."]; mainButton.enabled = NO;
    [waitForTools invalidate]; waitForTools = [NSTimer scheduledTimerWithTimeInterval:5 repeats:YES block:^(NSTimer* timer) { if ([self pythonThere]) { [timer invalidate]; [self refresh]; } }];
}
- (void)build {
    busy = YES; lastError = nil; chooseButton.enabled = NO; mainButton.title = @"Cancel"; bar.hidden = NO; bar.doubleValue = 0; bar.indeterminate = YES; [bar startAnimation:nil];
    found.stringValue = @"Building the game for this Mac. It runs on its own: you can leave this window open and do something else.";
    task = [NSTask new]; task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/python3"]; task.arguments = @[ @"-E", @"-s", script(), @"build", folder ];
    NSPipe* out = [NSPipe pipe]; task.standardOutput = out; task.standardError = [NSFileHandle fileHandleWithNullDevice];
    NSMutableString* pending = [NSMutableString new];
    out.fileHandleForReading.readabilityHandler = ^(NSFileHandle* h) {
        NSData* d = h.availableData; if (!d.length) { h.readabilityHandler = nil; return; }
        NSString* chunk = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] ?: @"";
        dispatch_async(dispatch_get_main_queue(), ^{
            [pending appendString:chunk]; NSRange r;
            while ((r = [pending rangeOfString:@"\n"]).location != NSNotFound) { NSString* line = [pending substringToIndex:r.location]; [pending deleteCharactersInRange:NSMakeRange(0, r.location + 1)]; [self buildLine:line]; }
        });
    };
    __weak Launcher* me = self;
    task.terminationHandler = ^(NSTask* t) { dispatch_async(dispatch_get_main_queue(), ^{ [me buildEnded:t.terminationStatus]; }); };
    NSError* e = nil; if (![task launchAndReturnError:&e]) { lastError = e.localizedDescription; [self buildEnded:1]; }
}
- (void)buildLine:(NSString*)line {
    if ([line hasPrefix:@"STAGE "]) { stage.stringValue = [[line substringFromIndex:6] capitalizedString]; bar.indeterminate = YES; [bar startAnimation:nil]; }
    else if ([line hasPrefix:@"PROGRESS "]) {
        NSArray* p = [[line substringFromIndex:9] componentsSeparatedByString:@" "]; double d = [p[0] doubleValue], n = [p[1] doubleValue];
        if (n > 0) { bar.indeterminate = NO; bar.doubleValue = d / n; stage.stringValue = [NSString stringWithFormat:@"%@: %.0f of %.0f", [stage.stringValue componentsSeparatedByString:@":"][0], d, n]; }
    }
    else if ([line hasPrefix:@"ERROR "]) lastError = [[line substringFromIndex:6] stringByReplacingOccurrencesOfString:@"\\n" withString:@"\n"];
    else if ([line hasPrefix:@"TIME "]) stage.stringValue = [NSString stringWithFormat:@"Built in %d min %d s", [[line substringFromIndex:5] intValue] / 60, [[line substringFromIndex:5] intValue] % 60];
}
- (void)buildEnded:(int)status {
    if (!busy) return;
    busy = NO; task = nil; [bar stopAnimation:nil]; bar.hidden = YES;
    if (status != 0) {
        NSAlert* a = [NSAlert new]; a.messageText = lastError ? @"The build stopped" : @"The build was cancelled";
        a.informativeText = lastError ? [lastError stringByAppendingString:@"\n\nThe logs are in ~/Library/Application Support/K2XPC/build."] : @"";
        if (lastError) [a beginSheetModalForWindow:win completionHandler:nil];
        stage.stringValue = @"";
    }
    [self refresh];
}
- (void)play {
    mainButton.enabled = NO;
    [self python:@[ @"launch", folder ] done:^(NSDictionary* l) {
        if (!l || [l[@"problems"] count]) { [self refresh]; return; }
        NSWorkspaceOpenConfiguration* c = [NSWorkspaceOpenConfiguration configuration]; c.arguments = l[@"args"]; c.environment = l[@"env"]; c.activates = YES; c.createsNewApplicationInstance = YES;
        [NSWorkspace.sharedWorkspace openApplicationAtURL:[NSURL fileURLWithPath:l[@"app"]] configuration:c completionHandler:^(NSRunningApplication* __unused app, NSError* e) {
            dispatch_async(dispatch_get_main_queue(), ^{
                if (e) { NSAlert* a = [NSAlert alertWithError:e]; [a beginSheetModalForWindow:self->win completionHandler:nil]; self->mainButton.enabled = YES; return; }
                [NSApp terminate:nil];
            });
        }];
    }];
}
@end

int main(void) {
    @autoreleasepool { NSApplication* app = [NSApplication sharedApplication]; static Launcher* l; l = [Launcher new]; app.delegate = l; app.activationPolicy = NSApplicationActivationPolicyRegular; [app run]; }
    return 0;
}
