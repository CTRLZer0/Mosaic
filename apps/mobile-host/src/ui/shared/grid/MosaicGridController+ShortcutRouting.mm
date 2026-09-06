/*
 * Mosaic — Home Screen shortcut routing.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: stable deep-link routing and explicit shortcut-manager presentation.
 * Changelog:
 * - 2026-08-28: add clean navigation integration and shortcut launch routing.
 */
#import "MosaicGridController+ShortcutRouting.h"

#import "MosaicLibrary.h"
#import "MosaicShortcutController.h"
#import "MosaicLocalization.h"

NS_ASSUME_NONNULL_BEGIN

/// The existing grid owns launch presentation. This category intentionally
/// calls that private operation instead of duplicating launch policy.
@interface MosaicGridController (ShortcutRoutingPrivate)
- (void)launchEntry:(MOSAICLibraryEntry*)entry;
@end

@implementation MosaicGridController (ShortcutRouting)

- (void)installMosaicShortcutNavigationItem {
    for (UIBarButtonItem* item in self.navigationItem.rightBarButtonItems) {
        if ([item.accessibilityIdentifier isEqualToString:@"dev.mosaic.shortcuts"]) return;
    }

    UIBarButtonItem* shortcutButton = [[UIBarButtonItem alloc]
        initWithImage:[UIImage systemImageNamed:@"app.badge"]
                style:UIBarButtonItemStylePlain
               target:self
               action:@selector(openMosaicShortcutManager)];
    shortcutButton.accessibilityLabel = MOSAICL(@"ui.shortcut_routing.home_screen_shortcuts");
    shortcutButton.accessibilityIdentifier = @"dev.mosaic.shortcuts";

    NSMutableArray<UIBarButtonItem*>* items =
        [self.navigationItem.rightBarButtonItems mutableCopy] ?: [NSMutableArray array];
    [items addObject:shortcutButton];
    self.navigationItem.rightBarButtonItems = items;
}

- (void)openMosaicShortcutManager {
    MosaicShortcutController* controller = [[MosaicShortcutController alloc]
        initWithStyle:UITableViewStyleInsetGrouped];
    [self.navigationController pushViewController:controller animated:YES];
}

- (BOOL)handleMosaicLaunchURL:(NSURL*)url {
    if (![url.scheme.lowercaseString isEqualToString:@"mosaic"] ||
        ![url.host.lowercaseString isEqualToString:@"launch"]) {
        return NO;
    }

    NSString* entryID = url.path.stringByRemovingPercentEncoding;
    while ([entryID hasPrefix:@"/"]) {
        entryID = [entryID substringFromIndex:1];
    }
    if (entryID.length == 0 || [entryID containsString:@"/"]) {
        return NO;
    }

    MOSAICLibraryEntry* target = nil;
    for (MOSAICLibraryEntry* entry in MOSAICLibraryManager.sharedManager.apps) {
        if ([entry.entryID isEqualToString:entryID]) {
            target = entry;
            break;
        }
    }
    if (target == nil) {
        return NO;
    }

    [self launchEntry:target];
    return YES;
}

@end

NS_ASSUME_NONNULL_END
