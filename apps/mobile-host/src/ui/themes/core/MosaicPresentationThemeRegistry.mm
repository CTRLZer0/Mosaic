/*
 * Mosaic — presentation-theme registry and persisted selection.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicPresentationThemeRegistry.h"

#include <stdlib.h>

NSNotificationName const MosaicPresentationThemeDidChangeNotification =
    @"dev.mosaic.presentation-theme.did-change";
NSString* const MosaicPresentationThemeDefaultsKey = @"MosaicPresentationThemeIdentifier";
static NSString* const MosaicPresentationThemeErrorDomain = @"dev.mosaic.presentation-theme";

static NSString* _Nullable MosaicAutotestPresentationThemeIdentifier(void) {
    const char* value = getenv("MOSAIC_AUTOTEST_PRESENTATION_THEME");
    if (value == NULL || value[0] == '\0') return nil;
    NSString* identifier = [NSString stringWithUTF8String:value];
    return identifier.length > 0 ? identifier : nil;
}


void MosaicApplyActivePresentationVisualStyleToView(UIView* view) {
    if (view == nil) return;
    id<MosaicPresentationThemeProvider> provider = MosaicPresentationThemeRegistry.sharedRegistry.activeProvider;
    if ([provider respondsToSelector:@selector(applyVisualStyleToView:)]) {
        [provider applyVisualStyleToView:view];
    }
}

void MosaicApplyActivePresentationVisualStyleToViewTree(UIView* view) {
    if (view == nil) return;
    MosaicApplyActivePresentationVisualStyleToView(view);
    for (UIView* child in view.subviews) MosaicApplyActivePresentationVisualStyleToViewTree(child);
}

@interface MosaicPresentationThemeRegistry ()
@property(nonatomic, strong) NSMutableDictionary<NSString*, id<MosaicPresentationThemeProvider>>* mutableProviders;
@property(nonatomic, strong, readwrite, nullable) id<MosaicPresentationThemeProvider> activeProvider;
@end

@implementation MosaicPresentationThemeRegistry
+ (instancetype)sharedRegistry {
    static MosaicPresentationThemeRegistry* registry;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{ registry = [[self alloc] initPrivate]; });
    return registry;
}
- (instancetype)initPrivate {
    self = [super init];
    if (self) _mutableProviders = [NSMutableDictionary dictionary];
    return self;
}

- (NSArray<id<MosaicPresentationThemeProvider>>*)providers {
    NSArray* values = self.mutableProviders.allValues;
    return [values sortedArrayUsingComparator:^NSComparisonResult(id<MosaicPresentationThemeProvider> a,
                                                                   id<MosaicPresentationThemeProvider> b) {
        NSInteger left = a.descriptor.sortOrder;
        NSInteger right = b.descriptor.sortOrder;
        if (left < right) return NSOrderedAscending;
        if (left > right) return NSOrderedDescending;
        return [a.descriptor.displayName localizedCaseInsensitiveCompare:b.descriptor.displayName];
    }];
}

- (NSArray<id<MosaicPresentationThemeProvider>>*)providersForWindowScene:(UIWindowScene*)windowScene {
    if (windowScene == nil) return self.providers;
    NSMutableArray<id<MosaicPresentationThemeProvider>>* supported = [NSMutableArray array];
    for (id<MosaicPresentationThemeProvider> provider in self.providers) {
        BOOL accepts = ![provider respondsToSelector:@selector(supportsWindowScene:)] ||
            [provider supportsWindowScene:windowScene];
        if (accepts) [supported addObject:provider];
    }
    return supported;
}

- (nullable id<MosaicPresentationThemeProvider>)selectedProviderForWindowScene:(UIWindowScene*)windowScene {
    NSArray<id<MosaicPresentationThemeProvider>>* supported = [self providersForWindowScene:windowScene];
    id<MosaicPresentationThemeProvider> selected = self.selectedProvider;
    if ([supported containsObject:selected]) return selected;
    return supported.firstObject;
}


- (nullable id<MosaicPresentationThemeProvider>)activeProviderForWindowScene:(UIWindowScene*)windowScene {
    NSArray<id<MosaicPresentationThemeProvider>>* supported = [self providersForWindowScene:windowScene];
    id<MosaicPresentationThemeProvider> active = self.activeProvider;
    if (active != nil && [supported containsObject:active]) return active;
    return [self selectedProviderForWindowScene:windowScene];
}

- (void)markProviderActive:(id<MosaicPresentationThemeProvider>)provider {
    NSParameterAssert(provider != nil);
    NSAssert([self providerForIdentifier:provider.descriptor.identifier] == provider,
             @"Only a registered presentation provider can become active.");
    self.activeProvider = provider;
}

- (BOOL)hasExplicitSelection {
    NSString* forced = MosaicAutotestPresentationThemeIdentifier();
    if (forced.length > 0 && [self providerForIdentifier:forced] != nil) return YES;
    NSString* identifier = [NSUserDefaults.standardUserDefaults
        stringForKey:MosaicPresentationThemeDefaultsKey];
    return identifier.length > 0 && [self providerForIdentifier:identifier] != nil;
}
- (nullable NSString*)selectedThemeIdentifier {
    NSString* forced = MosaicAutotestPresentationThemeIdentifier();
    if (forced.length > 0 && [self providerForIdentifier:forced] != nil) return forced;
    NSString* identifier = [NSUserDefaults.standardUserDefaults stringForKey:MosaicPresentationThemeDefaultsKey];
    return identifier.length > 0 ? identifier : nil;
}

- (nullable id<MosaicPresentationThemeProvider>)selectedProvider {
    id<MosaicPresentationThemeProvider> selected = [self providerForIdentifier:self.selectedThemeIdentifier ?: @""];
    return selected ?: self.providers.firstObject;
}

- (void)registerProvider:(id<MosaicPresentationThemeProvider>)provider {
    NSString* identifier = provider.descriptor.identifier;
    NSParameterAssert(MosaicPresentationThemeIdentifierIsValid(identifier));
    id existing = self.mutableProviders[identifier];
    NSAssert(existing == nil || existing == provider,
             @"Presentation theme identifier '%@' is already registered.", identifier);
    self.mutableProviders[identifier] = provider;
}

- (nullable id<MosaicPresentationThemeProvider>)providerForIdentifier:(NSString*)identifier {
    return identifier.length > 0 ? self.mutableProviders[identifier] : nil;
}
- (BOOL)selectThemeIdentifier:(NSString*)identifier error:(NSError**)error {
    id<MosaicPresentationThemeProvider> provider = [self providerForIdentifier:identifier];
    if (provider == nil) {
        if (error != NULL) {
            *error = [NSError errorWithDomain:MosaicPresentationThemeErrorDomain code:1
                                     userInfo:@{NSLocalizedDescriptionKey:
                [NSString stringWithFormat:@"Unknown Mosaic presentation theme: %@", identifier ?: @""]}];
        }
        return NO;
    }
    NSString* previous = self.selectedThemeIdentifier;
    if ([previous isEqualToString:identifier]) return YES;
    [NSUserDefaults.standardUserDefaults setObject:identifier forKey:MosaicPresentationThemeDefaultsKey];
    [NSNotificationCenter.defaultCenter postNotificationName:MosaicPresentationThemeDidChangeNotification
                                                      object:self
                                                    userInfo:@{@"identifier": identifier,
                                                               @"previousIdentifier": previous ?: @""}];
    return YES;
}
@end
