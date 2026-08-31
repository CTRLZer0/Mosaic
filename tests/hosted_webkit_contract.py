#!/usr/bin/env python3
"""Structural guardrails for Mosaic's hosted WebKit/Rust compatibility path.

These checks intentionally do not validate WebKit behavior. They prevent future
refactors from silently reintroducing a second browser/rendering stack or
bypassing the generation-bound transport contracts that the native provider
relies on.
"""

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
guest_modes = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitDataStoreModes.inc")
rust_runloop = read("src/compatibility/shims/ios/appkit/MosaicRustBlockingRunLoop.inc")
host = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebView.inc")
host_core = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewCore.inc")
host_edges = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewEdgeCases.inc")
host_store = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewCookies.inc")
host_modes = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewDataStoreModes.inc")
registry = read("src/compatibility/src/ShimRegistry.cpp")

# Composition must remain layered over the existing AppKit/runner work rather
# than growing a second all-in-one Tauri implementation.
for token in (
    'MosaicHostedWebKitCore.inc',
    'MosaicHostedWebKitEdgeCases.inc',
    'MosaicHostedWebKitCookies.inc',
    'MosaicHostedWebKitDataStoreModes.inc',
    'MosaicRustBlockingRunLoop.inc',
):
    require(guest, token, "guest composition")
for token in (
    'MosaicGuestConsoleController+HostedWebViewCore.inc',
    'MosaicGuestConsoleController+HostedWebViewEdgeCases.inc',
    'MosaicGuestConsoleController+HostedWebViewCookies.inc',
    'MosaicGuestConsoleController+HostedWebViewDataStoreModes.inc',
):
    require(host, token, "host composition")

# The guest facade must never load or link the real browser engine. Only the
# mobile host may materialize native WKWebView objects from iPadOS WebKit.
for text, label in (
    (guest, "guest wrapper"),
    (guest_core, "guest core"),
    (guest_edges, "guest edges"),
    (guest_store, "guest store"),
    (guest_modes, "guest data-store modes"),
):
    forbid(text, '#import <WebKit/', label)
    forbid(text, '/System/Library/Frameworks/WebKit.framework/WebKit', label)
require(host_core, '/System/Library/Frameworks/WebKit.framework/WebKit', "native host")
require(host_core, 'NSClassFromString(@"WKWebView")', "native host")

# Desktop WebKit imports stay on the existing compatibility framework; no new
# runner browser framework is introduced.
require(registry, 'add("web", "WebKit", "@rpath/MosaicAppKitCompat.framework/MosaicAppKitCompat"',
        "shim registry")

# Rust/objc2 lifetime and callback contracts that are easy to regress.
require(guest_edges, 'strongToWeakObjectsMapTable', "guest lifetime")
require(guest_edges, 'webView:didCommitNavigation:', "Wry didCommit")
require(guest_edges, 'webView:decidePolicyForNavigationResponse:decisionHandler:',
        "Wry response policy")
require(guest_edges, 'webViewWebContentProcessDidTerminate:', "Wry process termination")
require(guest_edges, 'sel_registerName("activate")', "modern NSApplication activation")

# Cookie/browsing state is proxied to the host-native data store. The old
# in-guest array remains only as a pre-attachment/degraded fallback in Core.
for token in ('cookieGetAll', 'cookieSet', 'cookieDelete', 'dataStoreClear'):
    require(guest_store, token, "guest native data-store proxy")
    require(host_store, token, "host native data-store provider")
require(host_store, 'websiteDataStore', "native WKWebsiteDataStore")
require(host_store, 'httpCookieStore', "native WKHTTPCookieStore")
require(host_store, 'webview-sidecars', "bounded cookie sidecar")

# The selected Wry store identity must be applied before native WKWebView init,
# not by replacing or rebuilding a browser after it has started.
for token in ('nonPersistentDataStore', 'dataStoreForIdentifier:', 'dataStoreConfiguration'):
    require(guest_modes, token, "guest data-store mode proxy")
    require(host_modes, token, "host data-store mode provider")
require(host_modes, 'initWithFrame:configuration:', "pre-init native data-store hook")
forbid(host_modes, 'removeFromSuperview', "data-store mode must not rebuild a live WebView")

# Wry waits synchronously for some Cocoa callbacks while pumping NSRunLoop.
# Mosaic must service its existing control lane during those waits.
require(rust_runloop, 'acceptInputForMode:beforeDate:', "Rust blocking run loop")
if rust_runloop.count('MosaicPollInputEvents();') < 2:
    raise AssertionError("Rust blocking run loop must poll before and after the bounded wait")

print("hosted WebKit architecture contract: OK")
