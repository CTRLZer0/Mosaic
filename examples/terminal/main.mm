/*
 * Mosaic — Terminal example application.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Interactive AppKit guest used to exercise Mosaic's virtual CLI.
 * Changelog:
 * - 2026-08-28: initial terminal example with native macOS and Mosaic UI paths.
 */
#import <AppKit/AppKit.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/wait.h>

@interface NSView (MosaicTerminalExampleBridge)
- (NSDictionary*)mosaicDescription;
@end

static BOOL MosaicIsCompatibilityRuntime(void) {
    const char* bundle = std::getenv("MOSAIC_GUEST_BUNDLE_PATH");
    const char* frame = std::getenv("MOSAIC_GUEST_FRAME_KEY");
    return (bundle != nullptr && bundle[0] != '\0') ||
           (frame != nullptr && frame[0] != '\0');
}

@interface MosaicTerminalDescriptorView : NSView
@property(nonatomic, copy) NSString* mosaicType;
@property(nonatomic, copy) NSString* mosaicText;
@property(nonatomic, copy) NSString* mosaicPlaceholder;
@end

@implementation MosaicTerminalDescriptorView
- (NSDictionary*)mosaicDescription {
    return @{
        @"type" : self.mosaicType != nil ? self.mosaicType : @"terminalOutput",
        @"text" : self.mosaicText != nil ? self.mosaicText : @"",
        @"placeholder" : self.mosaicPlaceholder != nil ? self.mosaicPlaceholder : @"",
        @"x" : @(self.frame.origin.x),
        @"y" : @(self.frame.origin.y),
        @"width" : @(self.frame.size.width),
        @"height" : @(self.frame.size.height),
    };
}
@end

@class MosaicTerminalApplication;

@interface MosaicTerminalContentView : NSView
@property(nonatomic, assign) MosaicTerminalApplication* terminal;
@end

@interface MosaicTerminalApplication : NSApplication
@property(nonatomic, strong) NSWindow* terminalWindow;
@property(nonatomic, strong) MosaicTerminalContentView* mosaicContentView;
@property(nonatomic, strong) NSTextView* nativeOutputView;
@property(nonatomic, strong) NSTextField* nativeInputField;
@property(nonatomic, strong) NSMutableString* transcript;
@property(nonatomic, strong) NSMutableString* pendingInput;
@property(nonatomic, strong) NSMutableArray<NSString*>* history;
- (void)submitCommandString:(NSString*)command;
- (void)appendTranscript:(NSString*)text;
- (void)installMosaicTerminalUI;
- (void)installNativeTerminalUI;
- (void)nativeInputSubmitted:(id)sender;
- (void)publishTranscript;
- (void)stopTerminalAutotest;
@end

@implementation MosaicTerminalContentView
- (BOOL)acceptsFirstResponder { return YES; }

- (void)keyDown:(NSEvent*)event {
    NSString* characters = event.characters != nil ? event.characters : @"";
    if (event.keyCode == 36 || [characters isEqualToString:@"\r"] ||
        [characters isEqualToString:@"\n"]) {
        NSString* command = [self.terminal.pendingInput copy];
        [self.terminal.pendingInput setString:@""];
        [self.terminal submitCommandString:command];
        return;
    }
    if (event.keyCode == 51 || [characters isEqualToString:@"\b"] ||
        [characters isEqualToString:@"\x7f"]) {
        if (self.terminal.pendingInput.length > 0) {
            [self.terminal.pendingInput deleteCharactersInRange:
                NSMakeRange(self.terminal.pendingInput.length - 1, 1)];
        }
        return;
    }
    if (characters.length > 0) {
        [self.terminal.pendingInput appendString:characters];
    }
}
@end

@implementation MosaicTerminalApplication

- (void)finishLaunching {
    [super finishLaunching];
    self.transcript = [NSMutableString string];
    self.pendingInput = [NSMutableString string];
    self.history = [NSMutableArray array];

    self.terminalWindow = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, 820, 540)
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                            NSWindowStyleMaskResizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.terminalWindow.title = @"Terminal — Mosaic CLI Test";

    if (MosaicIsCompatibilityRuntime()) {
        [self installMosaicTerminalUI];
    } else {
        [self installNativeTerminalUI];
    }

    [self appendTranscript:
        @"Mosaic Terminal\n"
         "Virtual CLI integration test guest.\n"
         "Type `help` for example commands.\n\n"];

    [self.terminalWindow center];
    [self.terminalWindow makeKeyAndOrderFront:nil];
    [self activateIgnoringOtherApps:YES];

    if (std::getenv("MOSAIC_TERMINAL_AUTOTEST") != nullptr) {
        [self submitCommandString:@"printf 'alpha\\nbeta\\n' | grep beta | wc -l"];
        std::puts("Mosaic Terminal autotest completed");
        [self performSelector:@selector(stopTerminalAutotest) withObject:nil afterDelay:0.15];
    }
}

- (void)installMosaicTerminalUI {
    self.mosaicContentView = [[MosaicTerminalContentView alloc]
        initWithFrame:NSMakeRect(0, 0, 820, 540)];
    self.mosaicContentView.terminal = self;
    self.terminalWindow.contentView = self.mosaicContentView;

    MosaicTerminalDescriptorView* output = [[MosaicTerminalDescriptorView alloc]
        initWithFrame:NSMakeRect(18, 76, 784, 446)];
    output.mosaicType = @"terminalOutput";
    output.mosaicText = @"";
    [self.mosaicContentView addSubview:output];

    MosaicTerminalDescriptorView* input = [[MosaicTerminalDescriptorView alloc]
        initWithFrame:NSMakeRect(18, 18, 784, 44)];
    input.mosaicType = @"terminalInput";
    input.mosaicPlaceholder = @"Type a command and press Return";
    [self.mosaicContentView addSubview:input];

    [self.terminalWindow makeFirstResponder:self.mosaicContentView];
}

- (void)installNativeTerminalUI {
    NSView* content = self.terminalWindow.contentView;

    NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(18, 76, 784, 446)];
    scroll.hasVerticalScroller = YES;
    scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    self.nativeOutputView = [[NSTextView alloc] initWithFrame:scroll.contentView.bounds];
    self.nativeOutputView.editable = NO;
    self.nativeOutputView.selectable = YES;
    self.nativeOutputView.font = [NSFont monospacedSystemFontOfSize:13.0
                                                            weight:NSFontWeightRegular];
    self.nativeOutputView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    scroll.documentView = self.nativeOutputView;
    [content addSubview:scroll];

    self.nativeInputField = [[NSTextField alloc] initWithFrame:NSMakeRect(18, 22, 674, 36)];
    self.nativeInputField.placeholderString = @"Type a command and press Return";
    self.nativeInputField.font = [NSFont monospacedSystemFontOfSize:13.0
                                                             weight:NSFontWeightRegular];
    self.nativeInputField.target = self;
    self.nativeInputField.action = @selector(nativeInputSubmitted:);
    self.nativeInputField.autoresizingMask = NSViewWidthSizable;
    [content addSubview:self.nativeInputField];

    NSButton* run = [NSButton buttonWithTitle:@"Run" target:self
                                       action:@selector(nativeInputSubmitted:)];
    run.frame = NSMakeRect(704, 22, 98, 36);
    run.autoresizingMask = NSViewMinXMargin;
    [content addSubview:run];
}

- (void)nativeInputSubmitted:(id)sender {
    (void)sender;
    NSString* command = self.nativeInputField.stringValue != nil
        ? self.nativeInputField.stringValue
        : @"";
    self.nativeInputField.stringValue = @"";
    [self submitCommandString:command];
}

- (void)submitCommandString:(NSString*)command {
    NSString* trimmed = [command stringByTrimmingCharactersInSet:
        NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (trimmed.length == 0) {
        return;
    }

    [self.history addObject:trimmed];
    if (self.history.count > 64) {
        [self.history removeObjectAtIndex:0];
    }
    [self appendTranscript:[NSString stringWithFormat:@"$ %@\n", trimmed]];

    if ([trimmed isEqualToString:@"clear"]) {
        [self.transcript setString:@""];
        [self publishTranscript];
        return;
    }
    if ([trimmed isEqualToString:@"history"]) {
        NSMutableString* historyText = [NSMutableString string];
        NSUInteger number = 1;
        for (NSString* item in self.history) {
            [historyText appendFormat:@"%2lu  %@\n", (unsigned long)number++, item];
        }
        [self appendTranscript:historyText];
        return;
    }
    if ([trimmed isEqualToString:@"help"]) {
        [self appendTranscript:
            @"Try: pwd, ls -la, env, uname -a, id, date\n"
             "     echo hello | wc -c\n"
             "     printf 'c\\na\\nb\\n' | sort\n"
             "     mkdir -p demo && echo Mosaic > demo/test.txt && cat demo/test.txt\n"
             "Terminal-only commands: help, history, clear\n"];
        return;
    }

    FILE* pipe = popen(trimmed.UTF8String, "r");
    if (pipe == nullptr) {
        [self appendTranscript:@"popen: unable to start virtual command\n"];
        return;
    }

    NSMutableData* captured = [NSMutableData data];
    char buffer[4096];
    static const NSUInteger maxCapturedBytes = 128 * 1024;
    while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        const size_t length = std::strlen(buffer);
        if (captured.length + length > maxCapturedBytes) {
            const NSUInteger remaining = maxCapturedBytes - captured.length;
            if (remaining > 0) {
                [captured appendBytes:buffer length:remaining];
            }
            break;
        }
        [captured appendBytes:buffer length:length];
    }
    const int rawStatus = pclose(pipe);
    int status = rawStatus;
    if (rawStatus >= 0 && WIFEXITED(rawStatus)) {
        status = WEXITSTATUS(rawStatus);
    }
    NSString* output = [[NSString alloc] initWithData:captured encoding:NSUTF8StringEncoding];
    if (output.length > 0) {
        [self appendTranscript:output];
        if (![output hasSuffix:@"\n"]) {
            [self appendTranscript:@"\n"];
        }
    }
    if (status != 0) {
        [self appendTranscript:[NSString stringWithFormat:@"[exit status %d]\n", status]];
    }
}

- (void)appendTranscript:(NSString*)text {
    if (text.length == 0) {
        return;
    }
    [self.transcript appendString:text];
    static const NSUInteger maxTranscriptCharacters = 96 * 1024;
    if (self.transcript.length > maxTranscriptCharacters) {
        [self.transcript deleteCharactersInRange:
            NSMakeRange(0, self.transcript.length - maxTranscriptCharacters)];
    }
    [self publishTranscript];
}

- (void)publishTranscript {
    if (!MosaicIsCompatibilityRuntime()) {
        self.nativeOutputView.string = self.transcript;
        [self.nativeOutputView scrollRangeToVisible:
            NSMakeRange(self.nativeOutputView.string.length, 0)];
        return;
    }

    // Mosaic's current serialized AppKit bridge snapshots a view when it is
    // added. Publish a fresh descriptor after each completed terminal update;
    // the iOS host intentionally renders only the newest terminalOutput entry.
    MosaicTerminalDescriptorView* output = [[MosaicTerminalDescriptorView alloc]
        initWithFrame:NSMakeRect(18, 76, 784, 446)];
    output.mosaicType = @"terminalOutput";
    output.mosaicText = [self.transcript copy];
    [self.mosaicContentView addSubview:output];
}

- (void)stopTerminalAutotest {
    [self.terminalWindow orderOut:nil];
    [self stop:nil];
    NSEvent* wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                       location:NSZeroPoint
                                  modifierFlags:0
                                      timestamp:0
                                   windowNumber:0
                                        context:nil
                                        subtype:0
                                          data1:0
                                          data2:0];
    [self postEvent:wake atStart:YES];
}

@end

int main(int argc, const char* argv[]) {
    return NSApplicationMain(argc, argv);
}
