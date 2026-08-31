#!/usr/bin/env python3
"""Structural guardrails for Mosaic's hosted WebKit/Rust compatibility path."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def read(relative: str) -> str:
    path = ROOT / relative
    if not path.is_file():
        raise AssertionError(f"missing hosted WebKit contract file: {relative}")
    return path.read_text(encoding="utf-8")


def require(text: str, token: str, label: str) -> None:
    if token not in text:
        raise AssertionError(f"{label}: missing {token!r}")


def forbid(text: str, token: str, label: str) -> None:
    if token in text:
        raise AssertionError(f"{label}: forbidden {token!r}")


guest = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKit.inc")
guest_core = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitCore.inc")
guest_edges = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitEdgeCases.inc")
guest_store = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitCookies.inc")
guest_config = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitConfiguration.inc")
rust_runloop = read("src/compatibility/shims/ios/appkit/MosaicRustBlockingRunLoop.inc")
host = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebView.inc")
host_header = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebView.h")
host_module = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebView.mm")
host_core = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewCore.inc")
host_edges = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewEdgeCases.inc")
host_store = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewCookies.inc")
host_config = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewConfiguration.inc")
live_console = read("apps/mobile-host/MosaicGuestConsoleController+LiveConsole.mm")
mobile_cmake = read("apps/mobile-host/CMakeLists.txt")
registry = read("src/compatibility/src/ShimRegistry.cpp")

# Old timing-based mode bridges must stay gone. They globally hooked the native
# WKWebView initializer and raced creation metadata against a 25 ms fallback.
for obsolete in (
    "src/compatibility/shims/ios/appkit/MosaicHostedWebKitDataStoreModes.inc",
    "apps/mobile-host/MosaicGuestConsoleController+HostedWebViewDataStoreModes.inc",
):
    if (ROOT.joinpath(obsolete).exists():
        raise AssertionError(f"obsolete hosted WebKit mode bridge returned: {obsolete}")

for token in (
    "MosaicHostedWebKitCore.inc",
    "MosaicHostedWebKitEdgeCases.inc",
    "MosaicHostedWebKitCookies.inc",
    "MosaicHostedWebKitConfiguration.inc",
    "MosaicRustBlockingRunLoop.inc",
):
    require(guest, token, "guest composition")
for token in (
    "MosaicGuestConsoleController+HostedWebViewCore.inc",
    "MosaicGuestConsoleController+HostedWebViewEdgeCases.inc",
    "MosaicGuestConsoleController+HostedWebViewCookies.inc",
    "MosaicGuestConsoleController+HostedWebViewConfiguration.inc",
):
    require(host, token, "host composition")

# The provider is a real mobile-host module. LiveConsole remains the sole stdout
# parser and delegates records through a narrow header instead of compiling the
# WebKit implementation into its own translation unit.
require(mobile_cmake, "MosaicGuestConsoleController+HostedWebView.mm", "mobile-host build graph")
require(live_console, '#import "MosaicGuestConsoleController+HostedWebView.h"', "live console")
require(live_console, "MOSAICConsumeHostedWebViewRunnerLine", "live console")
forbid(live_console, "HostedWebView.inc", "live console implementation isolation")
require(host_header, "MOSAICConsumeHostedWebViewRunnerLine", "provider API")
require(host_module, 'MOSAICHostedWebViewMarker = @"__MOSAIC_WEBVIEW__"', "provider parser")

# The guest facade must never load/link the real browser engine. Only the mobile
# host may materialize iPadOS WebKit.
for text, label in (
    (guest, "guest wrapper"),
    (guest_core, "guest core"),
    (guest_edges, "guest edges"),
    (guest_store, "guest store"),
    (guest_config, "guest configuration"),
):
    forbid(text, '#import <WebKit/', label)
    forbid(text, '/System/Library/Frameworks/WebKit.framework/WebKit', label)
require(host_core, '/System/Library/Frameworks/WebKit.framework/WebKit', "native host")
require(host_core, 'NSClassFromString(@"WKWebView")', "native host")
require(registry, 'add("web", "WebKit", "@rpath/MosaicAppKitCompat.framework/MosaicAppKitCompat"',
        "shim registry")

# New main makes runner transport identity strict. Hosted WebKit creation must
# bind to that same slot+generation lease and may not restore a shared fallback.
require(host_config, "MOSAICRunnerTransportKeyParse", "slot-bound WebKit create")
require(host_config, "MOSAICRunnerAppGroupForInputKey", "slot app-group WebKit create")
forbid(host_config, "group.dev.mosaic.shared", "slot-bound WebKit create")

# Creation metadata is deterministic: the guest snapshots Wry settings into one
# allowlisted envelope; the host buffers create/scripts until it arrives and
# applies storage/preferences before native init. No timer or global native
# method replacement is permitted.
for token in (
    "webViewConfiguration",
    "dataStore",
    "elementFullscreenEnabled",
    "mediaTypesRequiringUserActionForPlayback",
    "limitsNavigationsToAppBoundDomains",
    "developerExtrasEnabled",
    "inactiveSchedulingPolicy",
):
    require(guest_config, token, "guest creation envelope")
    require(host_config, token, "host creation envelope")
require(host_config, "MosaicHostedPendingCreates", "deterministic pre-create buffering")
require(host_config, "setWebsiteDataStore:", "pre-init native data store")
require(host_config, "MosaicHostedApplyNativeCreationConfiguration", "pre-init configuration")
forbid(host_config, "dispatch_after", "creation configuration must not be timing-based")
forbid(host_config, "method_setImplementation", "native WebKit must not be globally hooked")

# Rust/objc2 lifetime and callback contracts that are easy to regress.
require(guest_edges, "strongToWeakObjectsMapTable", "guest lifetime")
require(guest_edges, "webView:didCommitNavigation:", "Wry didCommit")
require(guest_edges, "webView:decidePolicyForNavigationResponse:decisionHandler:",
        "Wry response policy")
require(guest_edges, "webViewWebContentProcessDidTerminate:", "Wry process termination")
require(guest_edges, 'sel_registerName("activate")', "modern NSApplication activation")

# Cookie/browsing state remains backed by the exact host WKWebsiteDataStore.
for token in ("cookieGetAll", "cookieSet", "cookieDelete", "dataStoreClear"):
    require(guest_store, token, "guest native data-store proxy")
    require(host_store, token, "host native data-store provider")
require(host_store, "websiteDataStore", "native WKWebsiteDataStore")
require(host_store, "httpCookieStore", "native WKHTTPCookieStore")
require(host_store, "webview-sidecars", "bounded cookie sidecar")

# Wry waits synchronously for some Cocoa callbacks while pumping NSRunLoop.
require(rust_runloop, "acceptInputForMode:beforeDate:", "Rust blocking run loop")
if rust_runloop.count("MosaicPollInputEvents();") < 2:
    raise AssertionError("Rust blocking run loop must poll before and after the bounded wait")

print("hosted WebKit architecture contract: OK")
