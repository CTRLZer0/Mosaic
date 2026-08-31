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
