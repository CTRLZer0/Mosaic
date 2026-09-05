/*
 * Mosaic — JSON localization runtime.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import <Foundation/Foundation.h>

NS_ASSUME_NONNULL_BEGIN

FOUNDATION_EXPORT NSString* const MOSAICLanguageDefaultsKey;
FOUNDATION_EXPORT NSNotificationName const MOSAICLanguageDidChangeNotification;

/// Stable-key lookup backed by locales/<code>.json. Call sites never carry
/// human-readable fallback text; English is the authoritative fallback catalog.
FOUNDATION_EXPORT NSString* MOSAICLocalizedString(NSString* key);
FOUNDATION_EXPORT NSString* MOSAICLocalizedFormat(NSString* key, ...);
FOUNDATION_EXPORT NSString* MOSAICLocalizedPluralString(NSString* key, NSInteger count);

FOUNDATION_EXPORT NSString* MOSAICCurrentLanguageCode(void);
FOUNDATION_EXPORT NSArray<NSDictionary<NSString*, id>*>* MOSAICAvailableLanguages(void);
/// nil or "system" restores automatic language selection.
FOUNDATION_EXPORT BOOL MOSAICSetLanguageCode(NSString* _Nullable code);

#define MOSAICL(key) MOSAICLocalizedString((key))
#define MOSAICLF(key, ...) MOSAICLocalizedFormat((key), __VA_ARGS__)

NS_ASSUME_NONNULL_END
