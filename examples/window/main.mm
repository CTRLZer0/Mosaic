#import <AppKit/AppKit.h>
#import <objc/runtime.h>

#include <cstdio>

@interface MosaicWindowDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic, strong) NSWindow* window;
@end

@implementation MosaicWindowDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    (void)notification;
    const NSRect frame = NSMakeRect(0, 0, 520, 320);
    self.window = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskResizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.window.title = @"Hello from Mosaic";
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    std::puts("AppKit guest delegate launched through Mosaic");
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)application {
    (void)application;
    return YES;
}

@end

int main() {
    @autoreleasepool {
        NSApplication* application = [NSApplication sharedApplication];
        MosaicWindowDelegate* delegate = [[MosaicWindowDelegate alloc] init];
        Protocol* applicationDelegateProtocol =
            NSProtocolFromString(@"NSApplicationDelegate");
        const struct objc_method_description launchDescription =
            protocol_getMethodDescription(
                applicationDelegateProtocol,
                @selector(applicationDidFinishLaunching:), NO, YES);
        if (applicationDelegateProtocol == nil ||
            ![delegate conformsToProtocol:applicationDelegateProtocol] ||
            launchDescription.name == nullptr) {
            return 11;
        }
        application.delegate = delegate;
        [application run];
    }
    return 0;
}
