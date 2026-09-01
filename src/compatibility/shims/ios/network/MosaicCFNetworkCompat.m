/*
 * Mosaic — CFNetwork compatibility facade
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: re-exports iOS CFNetwork and restores macOS proxy-key constants.
 * Changelog:
 * - 2026-08-28 — add the macOS-only proxy keys required by Qt 6 Network.
 */

#import <CoreFoundation/CoreFoundation.h>

// CFProxySupport declares these keys only for macOS. Keep the canonical
// string values so proxy dictionaries remain interoperable with CFNetwork.
#define MOSAIC_CFNETWORK_PROXY_KEY(name, value) \
    __attribute__((used, visibility("default"))) \
    const CFStringRef name = CFSTR(value)

MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesExceptionsList, "ExceptionsList");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesExcludeSimpleHostnames,
                           "ExcludeSimpleHostnames");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesFTPEnable, "FTPEnable");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesFTPPassive, "FTPPassive");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesFTPPort, "FTPPort");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesFTPProxy, "FTPProxy");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesGopherEnable, "GopherEnable");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesGopherPort, "GopherPort");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesGopherProxy, "GopherProxy");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesHTTPSEnable, "HTTPSEnable");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesHTTPSPort, "HTTPSPort");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesHTTPSProxy, "HTTPSProxy");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesRTSPEnable, "RTSPEnable");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesRTSPPort, "RTSPPort");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesRTSPProxy, "RTSPProxy");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesSOCKSEnable, "SOCKSEnable");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesSOCKSPort, "SOCKSPort");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesSOCKSProxy, "SOCKSProxy");
MOSAIC_CFNETWORK_PROXY_KEY(kCFNetworkProxiesProxyAutoDiscoveryEnable,
                           "ProxyAutoDiscoveryEnable");

#undef MOSAIC_CFNETWORK_PROXY_KEY
