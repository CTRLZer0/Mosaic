/*
 * Mosaic — AppKit Objective-C ABI catalog
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: bounded loader for class-specific selector type encodings captured
 * from a real macOS runtime by mosaic-objc-oracle.
 * Changelog:
 * - 2026-08-30: discover synchronized catalogs in the active runner app-group.
 * - 2026-08-30: initial read-only .mosaicabi catalog loader.
 */

static NSString* const kMosaicABICatalogHeader = @"MOSAIC-OBJC-ABI\t1";
static NSString* const kMosaicABICatalogFileName = @"objc-abi.mosaicabi";
static const NSUInteger kMosaicABICatalogMaxBytes = 4 * 1024 * 1024;
static const NSUInteger kMosaicABICatalogMaxRecords = 16384;

static NSMutableDictionary<NSString*, NSString*>* MosaicExternalInstanceABIs(void) {
    static NSMutableDictionary<NSString*, NSString*>* values;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ values = [NSMutableDictionary dictionary]; });
    return values;
}

static NSMutableDictionary<NSString*, NSString*>* MosaicExternalClassABIs(void) {
    static NSMutableDictionary<NSString*, NSString*>* values;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ values = [NSMutableDictionary dictionary]; });
    return values;
}

static NSString* MosaicABICatalogUnescape(NSString* value) {
    NSMutableString* result = [NSMutableString stringWithCapacity:value.length];
    BOOL escaped = NO;
    for (NSUInteger index = 0; index < value.length; ++index) {
        unichar character = [value characterAtIndex:index];
        if (!escaped) {
            if (character == '\\') escaped = YES;
            else [result appendFormat:@"%C", character];
            continue;
        }
        switch (character) {
            case 't': [result appendString:@"\t"]; break;
            case 'n': [result appendString:@"\n"]; break;
            case 'r': [result appendString:@"\r"]; break;
            case '\\': [result appendString:@"\\"]; break;
            default:
                [result appendString:@"\\"];
                [result appendFormat:@"%C", character];
                break;
        }
        escaped = NO;
    }
    if (escaped) [result appendString:@"\\"];
    return result;
}

static NSString* MosaicABICatalogKey(NSString* className, NSString* selector) {
    if (className.length == 0 || selector.length == 0) return nil;
    return [NSString stringWithFormat:@"%@\t%@", className, selector];
}

static NSURL* MosaicABICatalogURL(void) {
    const char* explicitPath = getenv("MOSAIC_APPKIT_ABI_CATALOG");
    if (explicitPath != NULL && explicitPath[0] != '\0') {
        NSString* path = [NSString stringWithUTF8String:explicitPath];
        if (path.length > 0) return [NSURL fileURLWithPath:path];
    }

    NSURL* runnerContainer = MosaicRunnerContainerURL();
    if (runnerContainer != nil) {
        NSURL* sharedCatalog = [[[runnerContainer
            URLByAppendingPathComponent:@"MosaicRunner" isDirectory:YES]
            URLByAppendingPathComponent:@"compat" isDirectory:YES]
            URLByAppendingPathComponent:kMosaicABICatalogFileName];
        if ([NSFileManager.defaultManager fileExistsAtPath:sharedCatalog.path]) {
            return sharedCatalog.standardizedURL;
        }
    }

    const char* guestBundlePath = getenv("MOSAIC_GUEST_BUNDLE_PATH");
    if (guestBundlePath == NULL || guestBundlePath[0] == '\0') return nil;
    NSString* bundlePath = [NSString stringWithUTF8String:guestBundlePath];
    if (bundlePath.length == 0) return nil;
    return [[[[NSURL fileURLWithPath:bundlePath isDirectory:YES]
        URLByAppendingPathComponent:@"Contents/Resources/Mosaic" isDirectory:YES]
        URLByAppendingPathComponent:kMosaicABICatalogFileName]
        standardizedURL];
}

static void MosaicLoadExternalABICatalog(void) {
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSURL* url = MosaicABICatalogURL();
        if (url == nil) return;
        NSNumber* size = nil;
        if (![url getResourceValue:&size forKey:NSURLFileSizeKey error:nil] ||
            size.unsignedIntegerValue == 0 ||
            size.unsignedIntegerValue > kMosaicABICatalogMaxBytes) return;

        NSData* data = [NSData dataWithContentsOfURL:url options:NSDataReadingMappedIfSafe error:nil];
        if (data.length == 0 || data.length > kMosaicABICatalogMaxBytes) return;
        NSString* text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (text.length == 0) return;
        NSArray<NSString*>* lines = [text componentsSeparatedByCharactersInSet:
            NSCharacterSet.newlineCharacterSet];
        if (lines.count == 0 || ![lines.firstObject isEqualToString:kMosaicABICatalogHeader]) return;

        NSUInteger accepted = 0;
        for (NSUInteger index = 1; index < lines.count && accepted < kMosaicABICatalogMaxRecords; ++index) {
            NSString* line = lines[index];
            if (line.length == 0) continue;
            NSArray<NSString*>* fields = [line componentsSeparatedByString:@"\t"];
            if (fields.count != 4) continue;
            NSString* kind = fields[0];
            NSString* className = MosaicABICatalogUnescape(fields[1]);
            NSString* selector = MosaicABICatalogUnescape(fields[2]);
            NSString* encoding = MosaicABICatalogUnescape(fields[3]);
            if ((![kind isEqualToString:@"I"] && ![kind isEqualToString:@"C"]) ||
                className.length == 0 || className.length > 256 ||
                selector.length == 0 || selector.length > 1024 ||
                encoding.length == 0 || encoding.length > 4096 ||
                [NSMethodSignature signatureWithObjCTypes:encoding.UTF8String] == nil) continue;
            NSString* key = MosaicABICatalogKey(className, selector);
            if (key == nil) continue;
            NSMutableDictionary* target = [kind isEqualToString:@"C"]
                ? MosaicExternalClassABIs()
                : MosaicExternalInstanceABIs();
            NSString* previous = target[key];
            if (previous != nil && ![previous isEqualToString:encoding]) {
                [target removeObjectForKey:key];
                continue;
            }
            target[key] = encoding;
            accepted += 1;
        }

        if (MosaicDiagnosticsEnabled()) {
            fprintf(stderr,
                    "[MosaicAppKit] external ABI catalog loaded: %lu records from %s\n",
                    (unsigned long)accepted, url.path.fileSystemRepresentation);
            fflush(stderr);
        }
    });
}

static NSMethodSignature* MosaicExternalABIMethodSignature(Class targetClass,
                                                            SEL selector,
                                                            BOOL classMethod) {
    if (targetClass == Nil || selector == NULL) return nil;
    MosaicLoadExternalABICatalog();
    NSDictionary* values = classMethod ? MosaicExternalClassABIs() : MosaicExternalInstanceABIs();
    NSString* selectorName = NSStringFromSelector(selector);

    for (Class current = targetClass; current != Nil; current = class_getSuperclass(current)) {
        NSString* className = NSStringFromClass(current);
        NSString* key = MosaicABICatalogKey(className, selectorName);
        NSString* encoding = key != nil ? values[key] : nil;
        if (encoding.length > 0) {
            return [NSMethodSignature signatureWithObjCTypes:encoding.UTF8String];
        }
    }
    return nil;
}
