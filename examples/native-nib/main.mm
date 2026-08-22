#import <AppKit/AppKit.h>

#include <cstdio>
#include <cstdlib>

@interface MosaicNibApplication : NSApplication
@end

@implementation MosaicNibApplication

- (void)stopGuestRunLoop {
    [self.windows makeObjectsPerformSelector:@selector(orderOut:) withObject:nil];
    [self stop:nil];
    NSEvent* wakeEvent = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                            location:NSZeroPoint
                                       modifierFlags:0
                                           timestamp:0
                                        windowNumber:0
                                             context:nil
                                             subtype:0
                                               data1:0
                                               data2:0];
    [self postEvent:wakeEvent atStart:YES];
}

@end

@interface MosaicNibDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic, assign) IBOutlet NSWindow* window;
@property(nonatomic, assign) IBOutlet NSTextField* label;
@end

@implementation MosaicNibDelegate

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    if (notification.object != NSApp || self.window == nil || self.label == nil) {
        std::fputs("native Cocoa guest did not receive its NIB outlets\n", stderr);
        std::exit(31);
    }
    if (![self.label.stringValue isEqualToString:@"This interface came from MainMenu.xib"]) {
        std::fputs("native Cocoa guest received the wrong NIB content\n", stderr);
        std::exit(32);
    }
    if (![NSBundle.mainBundle.bundleIdentifier isEqualToString:@"dev.mosaic.NativeNib"]) {
        std::fputs("native NIB guest received the wrong main bundle\n", stderr);
        std::exit(33);
    }

    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [NSApp performSelector:@selector(stopGuestRunLoop) withObject:nil afterDelay:0.15];
    std::puts("NSMainNibFile loaded the native Cocoa guest interface");
}

@end

int main(int argc, const char* argv[]) {
    return NSApplicationMain(argc, argv);
}
