/*
 * Mosaic — iPad Home Screen shortcut export.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: user-initiated Web Clip profile generation and Mosaic deep links.
 * Changelog:
 * - 2026-08-28: initial custom name/icon Home Screen shortcut exporter.
 */
#import "MosaicHomeShortcut.h"

NS_ASSUME_NONNULL_BEGIN

static NSString* const kMOSAICShortcutErrorDomain = @"dev.mosaic.shortcut";

static NSError* MOSAICShortcutError(NSInteger code, NSString* message) {
    return [NSError errorWithDomain:kMOSAICShortcutErrorDomain
                               code:code
                           userInfo:@{NSLocalizedDescriptionKey : message}];
}

static NSString* MOSAICTrimmedShortcutName(NSString* value) {
    NSString* trimmed = [value stringByTrimmingCharactersInSet:
        NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (trimmed.length <= 64) {
        return trimmed;
    }
    return [trimmed substringToIndex:64];
}

static UIImage* MOSAICShortcutIcon(UIImage* source) {
    const CGSize size = CGSizeMake(256.0, 256.0);
    UIGraphicsImageRendererFormat* format = [UIGraphicsImageRendererFormat defaultFormat];
    format.scale = 1.0;
    format.opaque = NO;
    UIGraphicsImageRenderer* renderer = [[UIGraphicsImageRenderer alloc]
        initWithSize:size format:format];
    return [renderer imageWithActions:^(UIGraphicsImageRendererContext* context) {
        (void)context;
        const CGFloat scale = MAX(size.width / MAX(source.size.width, 1.0),
                                  size.height / MAX(source.size.height, 1.0));
        const CGSize drawSize = CGSizeMake(source.size.width * scale,
                                           source.size.height * scale);
        const CGRect drawRect = CGRectMake((size.width - drawSize.width) * 0.5,
                                           (size.height - drawSize.height) * 0.5,
                                           drawSize.width,
                                           drawSize.height);
        [source drawInRect:drawRect];
    }];
}

static NSURL* MOSAICLaunchURL(NSString* entryID) {
    NSURLComponents* components = [[NSURLComponents alloc] init];
    components.scheme = @"mosaic";
    components.host = @"launch";
    components.path = [@"/" stringByAppendingString:entryID];
    return components.URL;
}

@implementation MOSAICHomeShortcutExporter

+ (nullable NSURL*)exportProfileForEntry:(MOSAICLibraryEntry*)entry
                                    name:(NSString*)name
                                    icon:(nullable UIImage*)icon
                                   error:(NSError** _Nullable)error {
    if (entry.entryID.length == 0) {
        if (error) *error = MOSAICShortcutError(1, @"L'app non ha un identificatore stabile.");
        return nil;
    }

    NSString* label = MOSAICTrimmedShortcutName(name);
    if (label.length == 0) {
        if (error) *error = MOSAICShortcutError(2, @"Inserisci un nome per la scorciatoia.");
        return nil;
    }

    UIImage* sourceIcon = icon ?: [MOSAICLibraryManager.sharedManager iconForEntry:entry];
    NSData* iconData = sourceIcon ? UIImagePNGRepresentation(MOSAICShortcutIcon(sourceIcon)) : nil;
    if (iconData.length == 0) {
        if (error) *error = MOSAICShortcutError(3, @"Non è stato possibile preparare l'icona.");
        return nil;
    }

    NSURL* launchURL = MOSAICLaunchURL(entry.entryID);
    if (launchURL.absoluteString.length == 0) {
        if (error) *error = MOSAICShortcutError(4, @"Non è stato possibile creare il link di avvio.");
        return nil;
    }

    NSString* profileUUID = NSUUID.UUID.UUIDString;
    NSString* clipUUID = NSUUID.UUID.UUIDString;
    NSString* stableSuffix = [entry.entryID.lowercaseString
        stringByReplacingOccurrencesOfString:@"_" withString:@"-"];

    NSDictionary* webClip = @{
        @"FullScreen" : @YES,
        @"Icon" : iconData,
        @"IsRemovable" : @YES,
        @"Label" : label,
        @"PayloadDescription" : @"Launches an imported macOS application in Mosaic.",
        @"PayloadDisplayName" : label,
        @"PayloadIdentifier" : [@"dev.mosaic.shortcut.webclip." stringByAppendingString:stableSuffix],
        @"PayloadType" : @"com.apple.webClip.managed",
        @"PayloadUUID" : clipUUID,
        @"PayloadVersion" : @1,
        @"Precomposed" : @YES,
        @"URL" : launchURL.absoluteString,
    };

    NSDictionary* profile = @{
        @"PayloadContent" : @[ webClip ],
        @"PayloadDescription" : @"Adds a removable Mosaic application shortcut to the Home Screen.",
        @"PayloadDisplayName" : [NSString stringWithFormat:@"Mosaic — %@", label],
        @"PayloadIdentifier" : [@"dev.mosaic.shortcut.profile." stringByAppendingString:stableSuffix],
        @"PayloadOrganization" : @"Mosaic",
        @"PayloadRemovalDisallowed" : @NO,
        @"PayloadType" : @"Configuration",
        @"PayloadUUID" : profileUUID,
        @"PayloadVersion" : @1,
    };

    NSError* serializationError = nil;
    NSData* data = [NSPropertyListSerialization dataWithPropertyList:profile
                                                               format:NSPropertyListXMLFormat_v1_0
                                                              options:0
                                                                error:&serializationError];
    if (data.length == 0) {
        if (error) *error = serializationError ?: MOSAICShortcutError(5, @"Profilo non valido.");
        return nil;
    }

    NSURL* directory = [NSURL fileURLWithPath:NSTemporaryDirectory() isDirectory:YES];
    directory = [directory URLByAppendingPathComponent:@"MosaicShortcuts" isDirectory:YES];
    NSError* directoryError = nil;
    if (![NSFileManager.defaultManager createDirectoryAtURL:directory
                                withIntermediateDirectories:YES
                                                 attributes:nil
                                                      error:&directoryError]) {
        if (error) *error = directoryError;
        return nil;
    }

    NSString* fileName = [NSString stringWithFormat:@"Mosaic-%@.mobileconfig", entry.entryID];
    NSURL* target = [directory URLByAppendingPathComponent:fileName];
    NSError* writeError = nil;
    if (![data writeToURL:target options:NSDataWritingAtomic error:&writeError]) {
        if (error) *error = writeError;
        return nil;
    }
    return target;
}

@end

NS_ASSUME_NONNULL_END
