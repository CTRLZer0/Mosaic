/*
 * Mosaic — shared VFS storage contract.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: app-group backed Mosaic VFS roots shared with the File Provider appex.
 * Changelog:
 * - 2026-08-29: initial shared-storage and non-destructive legacy migration.
 */
#import "MosaicSharedVFSStorage.h"

NSString* const MOSAICVFSAppGroupIdentifier = @"group.dev.mosaic.vfs";
NSString* const MOSAICVFSRootDirectoryName = @"MosaicVFS";

static NSString* const kMOSAICVFSMigrationMarker = @".migration-v1.complete";

NSURL* MOSAICSharedVFSContainerURL(void) {
    return [NSFileManager.defaultManager
        containerURLForSecurityApplicationGroupIdentifier:MOSAICVFSAppGroupIdentifier];
}

NSURL* MOSAICSharedVFSRootURL(void) {
    NSURL* container = MOSAICSharedVFSContainerURL();
    return container != nil ? [container URLByAppendingPathComponent:MOSAICVFSRootDirectoryName
                                                         isDirectory:YES] : nil;
}

static NSURL* MOSAICSharedVFSMountURL(NSString* name) {
    NSURL* root = MOSAICSharedVFSRootURL();
    return root != nil ? [root URLByAppendingPathComponent:name isDirectory:YES] : nil;
}

NSURL* MOSAICSharedVFSApplicationsURL(void) { return MOSAICSharedVFSMountURL(@"Applications"); }
NSURL* MOSAICSharedVFSFilesURL(void) { return MOSAICSharedVFSMountURL(@"Files"); }
NSURL* MOSAICSharedVFSAppDataURL(void) { return MOSAICSharedVFSMountURL(@"AppData"); }
NSURL* MOSAICSharedVFSSharedURL(void) { return MOSAICSharedVFSMountURL(@"Shared"); }

BOOL MOSAICEnsureSharedVFSLayout(NSError** error) {
    NSURL* root = MOSAICSharedVFSRootURL();
    if (root == nil) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:@"dev.mosaic.vfs.storage" code:1
                userInfo:@{NSLocalizedDescriptionKey:
                    @"Il contenitore app-group del VFS Mosaic non è disponibile."}];
        }
        return NO;
    }

    NSFileManager* fm = NSFileManager.defaultManager;
    NSArray<NSURL*>* directories = @[
        root,
        MOSAICSharedVFSApplicationsURL(),
        MOSAICSharedVFSFilesURL(),
        MOSAICSharedVFSAppDataURL(),
        MOSAICSharedVFSSharedURL(),
    ];
    for (NSURL* directory in directories) {
        NSError* createError = nil;
        if (![fm createDirectoryAtURL:directory withIntermediateDirectories:YES
                           attributes:nil error:&createError]) {
            if (error != NULL) *error = createError;
            return NO;
        }
    }
    return YES;
}

static BOOL MOSAICCopyDirectoryChildren(NSURL* source, NSURL* destination, NSError** error) {
    NSFileManager* fm = NSFileManager.defaultManager;
    BOOL sourceIsDirectory = NO;
    if (![fm fileExistsAtPath:source.path isDirectory:&sourceIsDirectory] || !sourceIsDirectory) return YES;

    NSArray<NSURL*>* children = [fm contentsOfDirectoryAtURL:source
                                 includingPropertiesForKeys:@[NSURLIsSymbolicLinkKey]
                                                    options:NSDirectoryEnumerationSkipsSubdirectoryDescendants
                                                      error:error];
    if (children == nil) return NO;

    for (NSURL* child in children) {
        NSNumber* isSymlink = nil;
        [child getResourceValue:&isSymlink forKey:NSURLIsSymbolicLinkKey error:nil];
        if (isSymlink.boolValue) continue;

        NSURL* target = [destination URLByAppendingPathComponent:child.lastPathComponent
                                                     isDirectory:NO];
        if ([fm fileExistsAtPath:target.path]) continue;
        NSError* copyError = nil;
        if (![fm copyItemAtURL:child toURL:target error:&copyError]) {
            if (error != NULL) *error = copyError;
            return NO;
        }
    }
    return YES;
}

BOOL MOSAICMigrateLegacyVFSIfNeeded(NSURL* legacyDocumentsURL, NSError** error) {
    if (legacyDocumentsURL == nil) return NO;
    if (!MOSAICEnsureSharedVFSLayout(error)) return NO;

    NSURL* root = MOSAICSharedVFSRootURL();
    NSURL* marker = [root URLByAppendingPathComponent:kMOSAICVFSMigrationMarker];
    if ([NSFileManager.defaultManager fileExistsAtPath:marker.path]) return YES;

    NSArray<NSDictionary<NSString*, NSURL*>*>* migrations = @[
        @{ @"source": [legacyDocumentsURL URLByAppendingPathComponent:@"Applications" isDirectory:YES],
           @"destination": MOSAICSharedVFSApplicationsURL() },
        @{ @"source": [legacyDocumentsURL URLByAppendingPathComponent:@"MosaicApplications" isDirectory:YES],
           @"destination": MOSAICSharedVFSApplicationsURL() },
        @{ @"source": [legacyDocumentsURL URLByAppendingPathComponent:@"Files" isDirectory:YES],
           @"destination": MOSAICSharedVFSFilesURL() },
        @{ @"source": [legacyDocumentsURL URLByAppendingPathComponent:@"AppData" isDirectory:YES],
           @"destination": MOSAICSharedVFSAppDataURL() },
        @{ @"source": [legacyDocumentsURL URLByAppendingPathComponent:@"Shared" isDirectory:YES],
           @"destination": MOSAICSharedVFSSharedURL() },
    ];

    for (NSDictionary<NSString*, NSURL*>* migration in migrations) {
        if (!MOSAICCopyDirectoryChildren(migration[@"source"], migration[@"destination"], error)) {
            return NO;
        }
    }

    NSData* markerData = [@"Mosaic VFS migration v1 complete\n" dataUsingEncoding:NSUTF8StringEncoding];
    return [markerData writeToURL:marker options:NSDataWritingAtomic error:error];
}
