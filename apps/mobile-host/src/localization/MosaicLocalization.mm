/*
 * Mosaic — JSON localization runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicLocalization.h"

#include <stdarg.h>
#include <stdlib.h>

NSString* const MOSAICLanguageDefaultsKey = @"MOSAICLanguage";
NSNotificationName const MOSAICLanguageDidChangeNotification = @"MOSAICLanguageDidChangeNotification";
NSString* const MOSAICLanguagePreviousCodeUserInfoKey = @"previousLanguageCode";
NSString* const MOSAICLanguageCurrentCodeUserInfoKey = @"languageCode";

static NSDictionary* MOSAICReadJSON(NSURL* url) {
    if (url == nil) return nil;
    NSData* data = [NSData dataWithContentsOfURL:url options:NSDataReadingMappedIfSafe error:nil];
    if (data.length == 0) return nil;
    id root = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    return [root isKindOfClass:NSDictionary.class] ? root : nil;
}

static NSDictionary* MOSAICLocalizationManifest(void) {
    static NSDictionary* manifest;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSURL* url = [NSBundle.mainBundle URLForResource:@"manifest"
                                           withExtension:@"json"
                                            subdirectory:@"locales"];
        if (url == nil) url = [NSBundle.mainBundle URLForResource:@"manifest" withExtension:@"json"];
        manifest = MOSAICReadJSON(url) ?: @{};
    });
    return manifest;
}

static NSArray<NSDictionary<NSString*, id>*>* MOSAICLanguageRecords(void) {
    id records = MOSAICLocalizationManifest()[@"languages"];
    return [records isKindOfClass:NSArray.class] ? records : @[];
}

static NSString* MOSAICNormalizedLanguageTag(NSString* identifier) {
    if (![identifier isKindOfClass:NSString.class] || identifier.length == 0) return @"";
    return [identifier stringByReplacingOccurrencesOfString:@"_" withString:@"-"];
}

static NSDictionary* MOSAICLanguageRecord(NSString* code) {
    NSString* normalized = MOSAICNormalizedLanguageTag(code);
    for (id candidate in MOSAICLanguageRecords()) {
        if (![candidate isKindOfClass:NSDictionary.class]) continue;
        NSDictionary* record = candidate;
        NSString* recordCode = [record[@"code"] isKindOfClass:NSString.class] ? record[@"code"] : nil;
        if (recordCode.length > 0 && [recordCode caseInsensitiveCompare:normalized] == NSOrderedSame)
            return record;
    }
    return nil;
}

static NSDictionary* MOSAICLanguageRecordForPreferredIdentifier(NSString* identifier) {
    NSString* normalized = MOSAICNormalizedLanguageTag(identifier);
    if (normalized.length == 0) return nil;

    NSDictionary* exact = MOSAICLanguageRecord(normalized);
    if (exact != nil) return exact;

    // Prefer the most specific declared locale first (for example zh-Hans
    // should match zh-Hans-CN before considering the generic language code).
    for (NSDictionary* record in MOSAICLanguageRecords()) {
        NSString* code = [record[@"code"] isKindOfClass:NSString.class] ? record[@"code"] : nil;
        if (code.length == 0) continue;
        NSString* prefix = [code stringByAppendingString:@"-"];
        if ([normalized rangeOfString:prefix options:(NSCaseInsensitiveSearch | NSAnchoredSearch)].location != NSNotFound)
            return record;
    }

    NSString* base = [normalized componentsSeparatedByString:@"-"].firstObject.lowercaseString;
    NSDictionary* baseRecord = MOSAICLanguageRecord(base);
    if (baseRecord != nil) return baseRecord;

    // Resolve Chinese region-only identifiers to the corresponding script
    // catalog. Apple normally exposes Hans/Hant, but zh-TW/zh-HK/zh-MO also
    // occur in persisted preferences and external locale identifiers.
    if ([base isEqualToString:@"zh"]) {
        NSString* lower = normalized.lowercaseString;
        BOOL traditional = [lower containsString:@"-hant"] ||
            [lower containsString:@"-tw"] || [lower containsString:@"-hk"] ||
            [lower containsString:@"-mo"];
        if (traditional) return MOSAICLanguageRecord(@"zh-Hant");
        BOOL simplified = [lower isEqualToString:@"zh"] ||
            [lower containsString:@"-hans"] || [lower containsString:@"-cn"] ||
            [lower containsString:@"-sg"];
        if (simplified) return MOSAICLanguageRecord(@"zh-Hans");
    }
    return nil;
}

static NSString* MOSAICDefaultLanguageCode(void) {
    id value = MOSAICLocalizationManifest()[@"default_locale"];
    return [value isKindOfClass:NSString.class] && [value length] > 0 ? value : @"en";
}

static NSDictionary* MOSAICCatalogForLanguage(NSString* code) {
    static NSMutableDictionary<NSString*, NSDictionary*>* cache;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ cache = [NSMutableDictionary dictionary]; });
    @synchronized (cache) {
        NSDictionary* cached = cache[code];
        if (cached != nil) return cached;
        NSDictionary* record = MOSAICLanguageRecord(code);
        NSString* filename = [record[@"file"] isKindOfClass:NSString.class] ? record[@"file"] : nil;
        NSString* stem = filename.stringByDeletingPathExtension;
        NSString* ext = filename.pathExtension.length > 0 ? filename.pathExtension : @"json";
        NSURL* url = stem.length > 0 ? [NSBundle.mainBundle URLForResource:stem withExtension:ext subdirectory:@"locales"] : nil;
        if (url == nil && stem.length > 0) url = [NSBundle.mainBundle URLForResource:stem withExtension:ext];
        NSDictionary* result = MOSAICReadJSON(url) ?: @{};
        cache[code] = result;
        return result;
    }
}

static id MOSAICCatalogValue(NSDictionary* catalog, NSString* key) {
    id node = catalog;
    for (NSString* component in [key componentsSeparatedByString:@"."]) {
        if (![node isKindOfClass:NSDictionary.class]) return nil;
        node = ((NSDictionary*)node)[component];
        if (node == nil) return nil;
    }
    return node;
}

NSString* MOSAICCurrentLanguageCode(void) {
    NSString* explicitCode = [NSUserDefaults.standardUserDefaults stringForKey:MOSAICLanguageDefaultsKey];
    if (explicitCode.length > 0 && ![explicitCode isEqualToString:@"system"] && MOSAICLanguageRecord(explicitCode) != nil)
        return explicitCode;
    for (NSString* preferred in NSLocale.preferredLanguages) {
        NSDictionary* record = MOSAICLanguageRecordForPreferredIdentifier(preferred);
        NSString* code = [record[@"code"] isKindOfClass:NSString.class] ? record[@"code"] : nil;
        if (code.length > 0) return code;
    }
    return MOSAICDefaultLanguageCode();
}

NSArray<NSDictionary<NSString*, id>*>* MOSAICAvailableLanguages(void) {
    return [MOSAICLanguageRecords() copy];
}

BOOL MOSAICSetLanguageCode(NSString* code) {
    NSString* previousLanguageCode = MOSAICCurrentLanguageCode();
    if (code.length == 0 || [code isEqualToString:@"system"]) {
        [NSUserDefaults.standardUserDefaults removeObjectForKey:MOSAICLanguageDefaultsKey];
    } else {
        if (MOSAICLanguageRecord(code) == nil) return NO;
        [NSUserDefaults.standardUserDefaults setObject:code forKey:MOSAICLanguageDefaultsKey];
    }
    NSString* currentLanguageCode = MOSAICCurrentLanguageCode();
    [NSNotificationCenter.defaultCenter postNotificationName:MOSAICLanguageDidChangeNotification
                                                      object:nil
                                                    userInfo:@{
        MOSAICLanguagePreviousCodeUserInfoKey: previousLanguageCode ?: @"",
        MOSAICLanguageCurrentCodeUserInfoKey: currentLanguageCode ?: @"",
    }];
    return YES;
}


static void MOSAICFlattenCatalogStrings(id node, NSString* prefix, NSMutableDictionary<NSString*, NSString*>* output) {
    if (![node isKindOfClass:NSDictionary.class]) return;
    [(NSDictionary*)node enumerateKeysAndObjectsUsingBlock:^(id key, id value, BOOL* stop) {
        (void)stop;
        if (![key isKindOfClass:NSString.class]) return;
        if (prefix.length == 0 && [key isEqualToString:@"_meta"]) return;
        NSString* path = prefix.length > 0 ? [prefix stringByAppendingFormat:@".%@", key] : key;
        if ([value isKindOfClass:NSString.class]) {
            output[path] = value;
        } else if ([value isKindOfClass:NSDictionary.class]) {
            MOSAICFlattenCatalogStrings(value, path, output);
        }
    }];
}

NSDictionary<NSString*, NSString*>* MOSAICLocalizationReplacementMap(
    NSString* previousLanguageCode, NSString* currentLanguageCode) {
    if (previousLanguageCode.length == 0 || currentLanguageCode.length == 0 ||
        [previousLanguageCode isEqualToString:currentLanguageCode]) return @{};
    NSMutableDictionary<NSString*, NSString*>* previous = [NSMutableDictionary dictionary];
    NSMutableDictionary<NSString*, NSString*>* current = [NSMutableDictionary dictionary];
    MOSAICFlattenCatalogStrings(MOSAICCatalogForLanguage(previousLanguageCode), @"", previous);
    MOSAICFlattenCatalogStrings(MOSAICCatalogForLanguage(currentLanguageCode), @"", current);
    NSMutableDictionary<NSString*, NSString*>* replacements = [NSMutableDictionary dictionary];
    NSMutableSet<NSString*>* ambiguous = [NSMutableSet set];
    [previous enumerateKeysAndObjectsUsingBlock:^(NSString* key, NSString* oldText, BOOL* stop) {
        (void)stop;
        NSString* newText = current[key];
        if (oldText.length == 0 || newText.length == 0 || [oldText isEqualToString:newText]) return;
        NSString* existing = replacements[oldText];
        if (existing != nil && ![existing isEqualToString:newText]) {
            [ambiguous addObject:oldText];
            [replacements removeObjectForKey:oldText];
        } else if (![ambiguous containsObject:oldText]) {
            replacements[oldText] = newText;
        }
    }];
    return [replacements copy];
}

static id MOSAICLocalizedValue(NSString* key) {
    if (key.length == 0) return nil;
    NSString* code = MOSAICCurrentLanguageCode();
    id value = MOSAICCatalogValue(MOSAICCatalogForLanguage(code), key);
    if (value != nil) return value;
    NSString* fallback = MOSAICDefaultLanguageCode();
    if (![fallback isEqualToString:code])
        value = MOSAICCatalogValue(MOSAICCatalogForLanguage(fallback), key);
    return value;
}

static NSString* MOSAICMissingLocalization(NSString* key) {
    static NSMutableSet<NSString*>* reported;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ reported = [NSMutableSet set]; });
    @synchronized (reported) {
        if (![reported containsObject:key]) {
            [reported addObject:key];
            NSLog(@"[MosaicLocalization] missing key: %@", key);
        }
    }
    return [NSString stringWithFormat:@"⟦%@⟧", key ?: @""];
}

NSString* MOSAICLocalizedString(NSString* key) {
    id value = MOSAICLocalizedValue(key);
    if ([value isKindOfClass:NSString.class]) return value;
    if ([value isKindOfClass:NSDictionary.class]) {
        id other = value[@"other"];
        if ([other isKindOfClass:NSString.class]) return other;
    }
    return MOSAICMissingLocalization(key);
}

static NSString* MOSAICPluralCategory(NSString* languageCode, NSInteger count) {
    NSString* lower = MOSAICNormalizedLanguageTag(languageCode).lowercaseString;
    NSString* base = [lower componentsSeparatedByString:@"-"].firstObject;
    NSInteger n = llabs((long long)count);
    NSInteger mod10 = n % 10;
    NSInteger mod100 = n % 100;

    if ([base isEqualToString:@"ja"] || [base isEqualToString:@"zh"] ||
        [base isEqualToString:@"ko"]) return @"other";
    if ([base isEqualToString:@"fr"] || [lower isEqualToString:@"pt-br"])
        return (n == 0 || n == 1) ? @"one" : @"other";
    if ([base isEqualToString:@"ru"]) {
        if (mod10 == 1 && mod100 != 11) return @"one";
        if (mod10 >= 2 && mod10 <= 4 && !(mod100 >= 12 && mod100 <= 14)) return @"few";
        if (mod10 == 0 || mod10 >= 5 || (mod100 >= 11 && mod100 <= 14)) return @"many";
        return @"other";
    }
    if ([base isEqualToString:@"pl"]) {
        if (n == 1) return @"one";
        if (mod10 >= 2 && mod10 <= 4 && !(mod100 >= 12 && mod100 <= 14)) return @"few";
        return @"many";
    }
    if ([base isEqualToString:@"ar"]) {
        if (n == 0) return @"zero";
        if (n == 1) return @"one";
        if (n == 2) return @"two";
        if (mod100 >= 3 && mod100 <= 10) return @"few";
        if (mod100 >= 11 && mod100 <= 99) return @"many";
        return @"other";
    }
    return n == 1 ? @"one" : @"other";
}

NSString* MOSAICLocalizedPluralString(NSString* key, NSInteger count) {
    id value = MOSAICLocalizedValue(key);
    if ([value isKindOfClass:NSString.class]) return value;
    if ([value isKindOfClass:NSDictionary.class]) {
        NSString* category = MOSAICPluralCategory(MOSAICCurrentLanguageCode(), count);
        id selected = value[category] ?: value[@"other"];
        if ([selected isKindOfClass:NSString.class]) return selected;
    }
    return MOSAICMissingLocalization(key);
}

NSString* MOSAICLocalizedFormat(NSString* key, ...) {
    NSString* format = MOSAICLocalizedString(key);
    va_list arguments;
    va_start(arguments, key);
    NSLocale* locale = [[NSLocale alloc] initWithLocaleIdentifier:MOSAICCurrentLanguageCode()];
    NSString* result = [[NSString alloc] initWithFormat:format locale:locale arguments:arguments];
    va_end(arguments);
    return result;
}
