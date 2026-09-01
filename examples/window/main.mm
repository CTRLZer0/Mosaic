/*
 * Mosaic — macOS compatibility runtime.
 * Copyright (C) 2025-2026 Mosaic contributors.
 *
 * This file is part of Mosaic and is licensed under the GNU AGPL-3.0-or-later.
 * See LICENSE for the complete license text.
 *
 * Module: AppKit window integration example.
 * Changelog: 2026-08-27 — Keep interactive guests alive; retain opt-in test exit.
 */

#import <AppKit/AppKit.h>
#import <objc/runtime.h>

#include <cstdio>
#include <cstdlib>

namespace {

bool shouldAutoCloseForTest() {
    const char* value = std::getenv("MOSAIC_WINDOW_AUTO_CLOSE");
    return value != nullptr && value[0] == '1';
}

}  // namespace

@interface MosaicWindowDelegate : NSObject <NSApplicationDelegate>
@property(nonatomic, strong) NSWindow* window;
@end

@implementation MosaicWindowDelegate

- (void)guestButtonPressed:(id)sender {
    (void)sender;
    std::puts("AppKit guest button dispatched its target/action");
}

- (void)stopNativeWindow {
    [self.window orderOut:nil];
    [NSApp stop:nil];
    NSEvent* wakeEvent = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                            location:NSZeroPoint
                                       modifierFlags:0
                                           timestamp:0
                                        windowNumber:0
                                             context:nil
                                             subtype:0
                                               data1:0
                                               data2:0];
    [NSApp postEvent:wakeEvent atStart:YES];
}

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
    NSTextField* label =
        [NSTextField labelWithString:@"Guest NSTextField attached to NSWindow.contentView"];
    label.frame = NSMakeRect(36, 136, 448, 32);
    label.alignment = NSTextAlignmentCenter;
    [self.window.contentView addSubview:label];
    NSButton* button = [NSButton buttonWithTitle:@"Run guest action"
                                          target:self
                                          action:@selector(guestButtonPressed:)];
    button.frame = NSMakeRect(160, 72, 200, 36);
    [self.window.contentView addSubview:button];
    [button performClick:nil];
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (shouldAutoCloseForTest()) {
        [self performSelector:@selector(stopNativeWindow) withObject:nil afterDelay:0.15];
    }
    std::puts("AppKit guest delegate launched through Mosaic");
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)application {
    (void)application;
    return NO;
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
