/*
 * Mosaic — fullscreen Space lifecycle support.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: removal and compaction of dedicated fullscreen Spaces.
 * Changelog:
 * - 2026-08-29: publish current-Space changes after fullscreen teardown.
 * - 2026-08-29: preserve destination identity when removing a lower-index Space.
 * - 2026-08-29: protect the selected primary Space from targeted removal.
 * - 2026-08-29: initial implementation.
 */
#import "MosaicWorkspaceCoordinator.h"

#import "MosaicDesktopWindowView.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMosaicWorkspaceDidChangeSpaceNotification =
    @"dev.mosaic.workspace.did-change-space";

@interface MosaicWorkspaceCoordinator (FullscreenSpacesPrivate)
@property(nonatomic, readwrite) NSInteger currentSpaceIndex;
@property(nonatomic, readwrite) NSInteger spaceCount;
@property(nonatomic, readwrite) NSInteger primarySpaceIndex;
- (NSString*)identifierForSpaceIndex:(NSInteger)index;
- (NSArray<MosaicDesktopWindowView*>*)desktopWindows;
- (void)persistWorkspaceMetadata;
- (void)rebuildMissionControlIfVisible;
@end

@implementation MosaicWorkspaceCoordinator (FullscreenSpaces)

- (void)removeSpaceAtIndex:(NSInteger)spaceIndex
 preferredDestinationIndex:(NSInteger)destinationIndex {
    if (self.spaceCount <= 1 || spaceIndex < 0 || spaceIndex >= self.spaceCount ||
        spaceIndex == self.primarySpaceIndex) return;

    NSInteger destination = MIN(MAX(destinationIndex, 0), self.spaceCount - 1);
    if (destination == spaceIndex) destination = spaceIndex > 0 ? spaceIndex - 1 : 1;
    NSInteger adjustedDestination = destination > spaceIndex ? destination - 1 : destination;

    NSString* removedID = [self identifierForSpaceIndex:spaceIndex];
    NSString* adjustedDestinationID = [self identifierForSpaceIndex:adjustedDestination];
    for (MosaicDesktopWindowView* window in [self desktopWindows]) {
        if ([window.spaceIdentifier isEqualToString:removedID]) {
            window.spaceIdentifier = adjustedDestinationID;
            continue;
        }
        NSArray<NSString*>* components = [window.spaceIdentifier componentsSeparatedByString:@"."];
        NSInteger index = components.count == 2 ? components.lastObject.integerValue : 0;
        if (index > spaceIndex) {
            window.spaceIdentifier = [self identifierForSpaceIndex:index - 1];
        }
    }

    NSInteger nextCurrent = self.currentSpaceIndex;
    if (nextCurrent == spaceIndex) nextCurrent = adjustedDestination;
    else if (nextCurrent > spaceIndex) nextCurrent -= 1;

    NSInteger nextPrimary = self.primarySpaceIndex;
    if (nextPrimary > spaceIndex) nextPrimary -= 1;

    self.spaceCount -= 1;
    self.currentSpaceIndex = MIN(MAX(nextCurrent, 0), self.spaceCount - 1);
    self.primarySpaceIndex = MIN(MAX(nextPrimary, 0), self.spaceCount - 1);
    [self persistWorkspaceMetadata];
    [self applyCurrentSpaceVisibility];
    [self persistWindowState];
    [self rebuildMissionControlIfVisible];
    [NSNotificationCenter.defaultCenter
        postNotificationName:kMosaicWorkspaceDidChangeSpaceNotification object:self];
}

@end

NS_ASSUME_NONNULL_END
