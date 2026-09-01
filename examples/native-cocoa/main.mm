#import <AppKit/AppKit.h>

#include <cstdio>
#include <cstdlib>

@interface MosaicNativeApplication : NSApplication
@property(nonatomic, strong) NSWindow* mosaicWindow;
@end

@implementation MosaicNativeApplication

- (void)stopGuestRunLoop {
    [self.mosaicWindow orderOut:nil];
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

- (void)finishLaunching {
    [super finishLaunching];
    if (![NSBundle.mainBundle.bundleIdentifier isEqualToString:@"dev.mosaic.NativeCocoa"]) {
        std::fputs("native Cocoa guest received the wrong main bundle\n", stderr);
        std::exit(21);
    }
    self.mosaicWindow =
        [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 560, 340)
                                    styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                              NSWindowStyleMaskResizable
                                      backing:NSBackingStoreBuffered
                                        defer:NO];
    self.mosaicWindow.title = @"Mosaic Native Cocoa Lifecycle";
    NSTextField* label = [NSTextField labelWithString:@"NSApplicationMain is running guest code"];
    label.frame = NSMakeRect(40, 145, 480, 32);
    label.alignment = NSTextAlignmentCenter;
    [self.mosaicWindow.contentView addSubview:label];
    [self.mosaicWindow center];
    [self.mosaicWindow makeKeyAndOrderFront:nil];
    [self activateIgnoringOtherApps:YES];
    [self performSelector:@selector(stopGuestRunLoop) withObject:nil afterDelay:0.15];
    std::puts("NSApplicationMain launched the native Cocoa guest");
}

@end

int main(int argc, const char* argv[]) {
    return NSApplicationMain(argc, argv);
}
