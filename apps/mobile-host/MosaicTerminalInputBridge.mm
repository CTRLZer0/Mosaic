/*
 * Mosaic — Terminal example UIKit bridge.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Renders Terminal.app's test-only serialized controls and forwards
 *         software-keyboard submissions through the normal guest input stream.
 * Changelog:
 * - 2026-08-28: initial terminal input/output bridge.
 */
#import "MosaicGuestConsoleController.h"
#import "MosaicLaunch.h"

#import <objc/runtime.h>
#import <QuartzCore/QuartzCore.h>

NS_ASSUME_NONNULL_BEGIN

@interface MosaicGuestConsoleController (MosaicTerminalInputBridgePrivate)
- (void)presentGuestState:(NSDictionary*)state;
- (void)mosaic_terminal_presentGuestState:(NSDictionary*)state;
- (void)mosaic_terminal_submit:(UITextField*)sender;
@end

static void MosaicConstrainTerminalView(UIView* view, UIView* canvas,
                                        NSDictionary* description,
                                        CGFloat guestWidth, CGFloat guestHeight) {
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [canvas addSubview:view];
    const CGFloat x = [description[@"x"] doubleValue] / guestWidth;
    const CGFloat width = [description[@"width"] doubleValue] / guestWidth;
    const CGFloat height = [description[@"height"] doubleValue] / guestHeight;
    const CGFloat top = (guestHeight - [description[@"y"] doubleValue] -
                         [description[@"height"] doubleValue]) / guestHeight;
    [NSLayoutConstraint activateConstraints:@[
        [NSLayoutConstraint constraintWithItem:view
                                     attribute:NSLayoutAttributeLeading
                                     relatedBy:NSLayoutRelationEqual
                                        toItem:canvas
                                     attribute:NSLayoutAttributeWidth
                                    multiplier:x constant:0],
        [NSLayoutConstraint constraintWithItem:view
                                     attribute:NSLayoutAttributeTop
                                     relatedBy:NSLayoutRelationEqual
                                        toItem:canvas
                                     attribute:NSLayoutAttributeHeight
                                    multiplier:top constant:0],
        [view.widthAnchor constraintEqualToAnchor:canvas.widthAnchor
                                       multiplier:MAX(0.01, width)],
        [view.heightAnchor constraintEqualToAnchor:canvas.heightAnchor
                                        multiplier:MAX(0.01, height)],
    ]];
}

@implementation MosaicGuestConsoleController (MosaicTerminalInputBridge)

+ (void)load {
    Method original = class_getInstanceMethod(self, @selector(presentGuestState:));
    Method replacement = class_getInstanceMethod(self,
        @selector(mosaic_terminal_presentGuestState:));
    if (original != NULL && replacement != NULL) {
        method_exchangeImplementations(original, replacement);
    }
}

- (void)mosaic_terminal_presentGuestState:(NSDictionary*)state {
    // Calls the original implementation after method_exchangeImplementations.
    [self mosaic_terminal_presentGuestState:state];

    NSArray* views = [state[@"views"] isKindOfClass:NSArray.class]
        ? state[@"views"] : @[];
    NSDictionary* outputDescription = nil;
    NSDictionary* inputDescription = nil;
    for (NSDictionary* description in views) {
        if (![description isKindOfClass:NSDictionary.class]) {
            continue;
        }
        NSString* type = description[@"type"];
        if ([type isEqualToString:@"terminalOutput"]) {
            // Terminal.app republishes complete transcript snapshots. Keeping
            // the last one avoids layering every historical snapshot.
            outputDescription = description;
        } else if ([type isEqualToString:@"terminalInput"]) {
            inputDescription = description;
        }
    }
    if (outputDescription == nil && inputDescription == nil) {
        return;
    }

    UIView* canvas = [self valueForKey:@"guestCanvasView"];
    if (![canvas isKindOfClass:UIView.class]) {
        return;
    }
    const CGFloat guestWidth = MAX(1.0, [state[@"width"] doubleValue]);
    const CGFloat guestHeight = MAX(1.0, [state[@"height"] doubleValue]);

    if (outputDescription != nil) {
        UITextView* output = [[UITextView alloc] initWithFrame:CGRectZero];
        output.backgroundColor = [UIColor colorWithWhite:0.055 alpha:0.96];
        output.textColor = [UIColor colorWithRed:0.80 green:0.94 blue:0.80 alpha:1.0];
        output.font = [UIFont monospacedSystemFontOfSize:13.0
                                                  weight:UIFontWeightRegular];
        output.editable = NO;
        output.selectable = YES;
        output.alwaysBounceVertical = YES;
        output.text = [outputDescription[@"text"] isKindOfClass:NSString.class]
            ? outputDescription[@"text"] : @"";
        output.textContainerInset = UIEdgeInsetsMake(12, 12, 12, 12);
        output.layer.cornerRadius = 10.0;
        output.clipsToBounds = YES;
        MosaicConstrainTerminalView(output, canvas, outputDescription,
                                    guestWidth, guestHeight);
        if (output.text.length > 0) {
            [output scrollRangeToVisible:NSMakeRange(output.text.length, 0)];
        }
    }

    if (inputDescription != nil) {
        UITextField* input = [[UITextField alloc] initWithFrame:CGRectZero];
        input.backgroundColor = [UIColor colorWithWhite:0.10 alpha:0.98];
        input.textColor = UIColor.whiteColor;
        input.tintColor = UIColor.systemGreenColor;
        input.font = [UIFont monospacedSystemFontOfSize:14.0
                                                 weight:UIFontWeightRegular];
        input.borderStyle = UITextBorderStyleRoundedRect;
        input.autocorrectionType = UITextAutocorrectionTypeNo;
        input.autocapitalizationType = UITextAutocapitalizationTypeNone;
        input.smartQuotesType = UITextSmartQuotesTypeNo;
        input.smartDashesType = UITextSmartDashesTypeNo;
        input.returnKeyType = UIReturnKeyDone;
        input.clearButtonMode = UITextFieldViewModeWhileEditing;
        NSString* placeholder = [inputDescription[@"placeholder"]
            isKindOfClass:NSString.class] ? inputDescription[@"placeholder"] : @"Command";
        input.placeholder = placeholder;
        [input addTarget:self action:@selector(mosaic_terminal_submit:)
         forControlEvents:UIControlEventEditingDidEndOnExit];
        MosaicConstrainTerminalView(input, canvas, inputDescription,
                                    guestWidth, guestHeight);
    }
}

- (void)mosaic_terminal_submit:(UITextField*)sender {
    NSString* command = sender.text ?: @"";
    if (command.length == 0) {
        return;
    }
    NSString* inputKey = [self valueForKey:@"guestInputKey"];
    if (![inputKey isKindOfClass:NSString.class] || inputKey.length == 0) {
        return;
    }

    NSDictionary* textDown = @{
        @"kind" : @"keyDown",
        @"keyCode" : @0,
        @"characters" : command,
        @"charactersIgnoringModifiers" : command,
        @"modifiers" : @0,
        @"repeat" : @NO,
    };
    NSDictionary* textUp = @{
        @"kind" : @"keyUp",
        @"keyCode" : @0,
        @"characters" : command,
        @"charactersIgnoringModifiers" : command,
        @"modifiers" : @0,
        @"repeat" : @NO,
    };
    NSDictionary* enterDown = @{
        @"kind" : @"keyDown",
        @"keyCode" : @36,
        @"characters" : @"\r",
        @"charactersIgnoringModifiers" : @"\r",
        @"modifiers" : @0,
        @"repeat" : @NO,
    };
    NSDictionary* enterUp = @{
        @"kind" : @"keyUp",
        @"keyCode" : @36,
        @"characters" : @"\r",
        @"charactersIgnoringModifiers" : @"\r",
        @"modifiers" : @0,
        @"repeat" : @NO,
    };
    (void)MOSAICSendGuestInputEvent(inputKey, textDown);
    (void)MOSAICSendGuestInputEvent(inputKey, textUp);
    (void)MOSAICSendGuestInputEvent(inputKey, enterDown);
    (void)MOSAICSendGuestInputEvent(inputKey, enterUp);

    sender.text = @"";
    [sender becomeFirstResponder];
}

@end

NS_ASSUME_NONNULL_END
