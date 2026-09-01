/*
 * Mosaic — hosted native WebKit provider composition
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: composes the single native iPadOS WKWebView provider with generic
 *         desktop WebKit lifecycle, UI-delegate, JavaScript/content-world,
 *         downloads/authentication, navigation state, data artifacts,
 *         content rules, data-store and deterministic pre-init configuration.
 */

#include "MosaicGuestConsoleController+HostedWebViewCore.inc"
#include "MosaicGuestConsoleController+HostedWebViewEdgeCases.inc"
#include "MosaicGuestConsoleController+HostedWebViewBackground.inc"
#include "MosaicGuestConsoleController+HostedWebViewAutoresizing.inc"
#include "MosaicGuestConsoleController+HostedWebViewCookies.inc"
#include "MosaicGuestConsoleController+HostedWebViewCookieAdvanced.inc"
#include "MosaicGuestConsoleController+HostedWebViewWebsiteData.inc"
#include "MosaicGuestConsoleController+HostedWebViewUIDelegate.inc"
#include "MosaicGuestConsoleController+HostedWebViewFileUpload.inc"
#include "MosaicGuestConsoleController+HostedWebViewModernJavaScript.inc"
#include "MosaicGuestConsoleController+HostedWebViewFrameSnapshots.inc"
#include "MosaicGuestConsoleController+HostedWebViewModernOrdering.inc"
#include "MosaicGuestConsoleController+HostedWebViewDownloads.inc"
#include "MosaicGuestConsoleController+HostedWebViewDownloadResume.inc"
#include "MosaicGuestConsoleController+HostedWebViewAuthentication.inc"
#include "MosaicGuestConsoleController+HostedWebViewNavigation.inc"
#include "MosaicGuestConsoleController+HostedWebViewFind.inc"
#include "MosaicGuestConsoleController+HostedWebViewContentRules.inc"
#include "MosaicGuestConsoleController+HostedWebViewArtifacts.inc"
#include "MosaicGuestConsoleController+HostedWebViewConfiguration.inc"
#include "MosaicGuestConsoleController+HostedWebViewNewWindows.inc"
#include "MosaicGuestConsoleController+HostedWebViewConstructionBarrier.inc"
#include "MosaicGuestConsoleController+HostedWebViewPresentation.inc"

static BOOL MosaicHostedProviderAllowed(NSUInteger index) {
    const char* skipValue = getenv("MOSAIC_HOSTED_PROVIDER_SKIP");
    if (skipValue != NULL && *skipValue != '\0') {
        const char* cursor = skipValue;
        while (*cursor != '\0') {
            char* end = NULL;
            unsigned long skipped = strtoul(cursor, &end, 10);
            if (end != cursor && skipped == (unsigned long)index) return NO;
            if (end == cursor) { cursor++; continue; }
            cursor = *end == ',' ? end + 1 : end;
        }
    }
    const char* limitValue = getenv("MOSAIC_HOSTED_PROVIDER_LIMIT");
    if (limitValue == NULL || *limitValue == '\0') return YES;
    char* end = NULL;
    unsigned long limit = strtoul(limitValue, &end, 10);
    if (end == limitValue) return YES;
    return index < (NSUInteger)limit;
}

static void MosaicHostedInstallAllProviders(void) {
    // Keep a device-only escape hatch while diagnosing framework regressions.
    // The default remains enabled; setting this variable to 1 lets a smoke run
    // prove whether a crash is caused by the provider dispatch chain itself.
    const char* disabled = getenv("MOSAIC_DISABLE_HOSTED_PROVIDERS");
    if (disabled != NULL && strcmp(disabled, "1") == 0) return;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        NSUInteger index = 0;
#define MOSAIC_INSTALL_PROVIDER(call) \
        do { if (MosaicHostedProviderAllowed(index++)) (call)(); } while (0)
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallNativeRustContracts);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallBackgroundProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallAutoresizingProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallNativeDataStoreProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallAdvancedCookieProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallWebsiteDataProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallUIDelegateProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallFileUploadProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallModernJavaScriptProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallFrameSnapshotProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallModernOrderingGuard);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallDownloadProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallDownloadResumeProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallAuthenticationProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallNavigationStateProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallFindProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallContentRuleProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallArtifactProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallCreationConfigurationProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallNewWindowProvider);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallConstructionBarrier);
        MOSAIC_INSTALL_PROVIDER(MosaicHostedInstallPresentationProvider);
#undef MOSAIC_INSTALL_PROVIDER
    });
}
