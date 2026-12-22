// macOS: recycle() of dialogs.h. A save the player chose to delete goes to the Trash, as it goes to the recycle bin on Windows.
#import <Foundation/Foundation.h>
bool kz_mac_trash(const char* path) {
    @autoreleasepool {
        NSURL* u = [NSURL fileURLWithPath:[NSString stringWithUTF8String:path]]; NSError* e = nil;
        return [[NSFileManager defaultManager] trashItemAtURL:u resultingItemURL:nil error:&e] == YES;
    }
}
