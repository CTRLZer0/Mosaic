/*
 * Mosaic — semantic visual-role metadata for presentation styles.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#import "MosaicVisualRole.h"

#import <objc/runtime.h>

static const void* kMosaicVisualRoleKey = &kMosaicVisualRoleKey;
static const void* kMosaicVisualMetadataKey = &kMosaicVisualMetadataKey;

@implementation UIView (MosaicVisualRole)
- (void)setMosaicVisualRole:(NSString* _Nullable)role {
    objc_setAssociatedObject(self, kMosaicVisualRoleKey, role,
                             OBJC_ASSOCIATION_COPY_NONATOMIC);
}
- (NSString* _Nullable)mosaicVisualRole {
    return objc_getAssociatedObject(self, kMosaicVisualRoleKey);
}
- (void)setMosaicVisualMetadata:(NSDictionary<NSString*, id>* _Nullable)metadata {
    objc_setAssociatedObject(self, kMosaicVisualMetadataKey, metadata, OBJC_ASSOCIATION_COPY_NONATOMIC);
}
- (NSDictionary<NSString*, id>* _Nullable)mosaicVisualMetadata {
    return objc_getAssociatedObject(self, kMosaicVisualMetadataKey);
}
@end

NSString* const MosaicVisualRoleDesktopWallpaper = @"desktop.wallpaper";
NSString* const MosaicVisualRoleWindow = @"window";
NSString* const MosaicVisualRoleWindowSurface = @"window.surface";
NSString* const MosaicVisualRoleWindowTitleBar = @"window.titlebar";
NSString* const MosaicVisualRoleWindowContent = @"window.content";
NSString* const MosaicVisualRoleWindowChromeControl = @"window.chrome-control";
NSString* const MosaicVisualRoleAppIcon = @"app-icon";
NSString* const MosaicVisualRoleDock = @"dock";
NSString* const MosaicVisualRoleDockSurface = @"dock.surface";
NSString* const MosaicVisualRoleDockSystemControl = @"dock.system-control";
NSString* const MosaicVisualRoleDockIndicator = @"dock.indicator";
NSString* const MosaicVisualRoleLibraryCell = @"library.cell";
NSString* const MosaicVisualRoleLibrarySectionHeader = @"library.section-header";
NSString* const MosaicVisualRoleSettingsSidebar = @"settings.sidebar";
NSString* const MosaicVisualRoleSettingsDetail = @"settings.detail";
NSString* const MosaicVisualRoleSettingsHero = @"settings.hero";
NSString* const MosaicVisualRoleSettingsHeroIcon = @"settings.hero-icon";
NSString* const MosaicVisualRoleSettingsSearchField = @"settings.search-field";
NSString* const MosaicVisualRoleSettingsRow = @"settings.row";
NSString* const MosaicVisualRoleStoreCard = @"store.card";
NSString* const MosaicVisualRoleStoreSectionHeader = @"store.section-header";
NSString* const MosaicVisualRoleStorePriceAction = @"store.price-action";
NSString* const MosaicVisualRoleStoreReviewCard = @"store.review-card";
NSString* const MosaicVisualRoleStoreScreenshot = @"store.screenshot";
NSString* const MosaicVisualRoleStoreMetricStrip = @"store.metric-strip";
NSString* const MosaicVisualRoleTechnicalField = @"technical.field";
NSString* const MosaicVisualRoleTechnicalRule = @"technical.rule";
NSString* const MosaicVisualRoleTechnicalListRow = @"technical.list-row";
NSString* const MosaicVisualRoleModalSurface = @"modal.surface";
NSString* const MosaicVisualRoleOverlayBackground = @"overlay.background";
NSString* const MosaicVisualRoleSwitcherCard = @"switcher.card";
NSString* const MosaicVisualRoleContentPreview = @"content.preview";
NSString* const MosaicVisualRoleDisplayTitle = @"text.display-title";
NSString* const MosaicVisualRoleEditorialText = @"text.editorial";
NSString* const MosaicVisualRoleSpecLabel = @"text.spec-label";
NSString* const MosaicVisualRoleSpecValue = @"text.spec-value";
NSString* const MosaicVisualRolePrimaryAction = @"action.primary";
NSString* const MosaicVisualRoleSecondaryAction = @"action.secondary";
