#import <AppKit/AppKit.h>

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
        application.delegate = delegate;
        [application run];
    }
    return 0;
}
