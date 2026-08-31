#!/usr/bin/env python3
"""Structural guardrails for Mosaic's hosted system-WebKit compatibility path."""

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
guest_ui = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitUIDelegate.inc")
guest_modern_js = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitModernJavaScript.inc")
guest_downloads = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitDownloads.inc")
guest_auth = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitAuthentication.inc")
guest_legacy = read("src/compatibility/shims/ios/appkit/MosaicLegacyWebKitAdapter.inc")
guest_config = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitConfiguration.inc")
rust_runloop = read("src/compatibility/shims/ios/appkit/MosaicRustBlockingRunLoop.inc")
host = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebView.inc")
host_header = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebView.h")
host_module = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebView.mm")
host_core = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewCore.inc")
host_edges = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewEdgeCases.inc")
host_store = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewCookies.inc")
host_ui = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewUIDelegate.inc")
host_modern_js = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewModernJavaScript.inc")
host_downloads = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewDownloads.inc")
host_auth = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewAuthentication.inc")
host_config = read("apps/mobile-host/MosaicGuestConsoleController+HostedWebViewConfiguration.inc")
live_console = read("apps/mobile-host/MosaicGuestConsoleController+LiveConsole.mm")
mobile_cmake = read("apps/mobile-host/CMakeLists.txt")
registry = read("src/compatibility/src/ShimRegistry.cpp")

# Old timing-based mode bridges must stay gone. They globally hooked the native
# WKWebView initializer and raced creation metadata against a timer.
for obsolete in (
    "src/compatibility/shims/ios/appkit/MosaicHostedWebKitDataStoreModes.inc",
    "apps/mobile-host/MosaicGuestConsoleController+HostedWebViewDataStoreModes.inc",
):
    if ROOT.joinpath(obsolete).exists():
        raise AssertionError(f"obsolete hosted WebKit mode bridge returned: {obsolete}")

for token in (
    "MosaicHostedWebKitCore.inc",
    "MosaicHostedWebKitEdgeCases.inc",
    "MosaicHostedWebKitCookies.inc",
    "MosaicHostedWebKitUIDelegate.inc",
    "MosaicHostedWebKitModernJavaScript.inc",
    "MosaicHostedWebKitDownloads.inc",
    "MosaicHostedWebKitAuthentication.inc",
    "MosaicLegacyWebKitAdapter.inc",
    "MosaicHostedWebKitConfiguration.inc",
    "MosaicRustBlockingRunLoop.inc",
):
    require(guest, token, "guest composition")
for token in (
    "MosaicGuestConsoleController+HostedWebViewCore.inc",
    "MosaicGuestConsoleController+HostedWebViewEdgeCases.inc",
    "MosaicGuestConsoleController+HostedWebViewCookies.inc",
    "MosaicGuestConsoleController+HostedWebViewUIDelegate.inc",
    "MosaicGuestConsoleController+HostedWebViewModernJavaScript.inc",
    "MosaicGuestConsoleController+HostedWebViewDownloads.inc",
    "MosaicGuestConsoleController+HostedWebViewAuthentication.inc",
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

# The guest facade must never load/link a browser engine. Only the mobile host
# may materialize native iPadOS WebKit. New generic modules must not contain
# framework-specific application hacks.
guest_modules = (
    (guest, "guest wrapper"),
    (guest_core, "guest core"),
    (guest_edges, "guest edges"),
    (guest_store, "guest store"),
    (guest_ui, "guest UI delegate"),
    (guest_modern_js, "guest modern JavaScript"),
    (guest_downloads, "guest downloads"),
    (guest_auth, "guest authentication"),
    (guest_legacy, "guest legacy adapter"),
    (guest_config, "guest configuration"),
)
for text, label in guest_modules:
    forbid(text, '#import <WebKit/', label)
    forbid(text, '/System/Library/Frameworks/WebKit.framework/WebKit', label)
for text, label in (
    (guest_ui, "generic UI delegate"),
    (guest_modern_js, "generic modern JavaScript"),
    (guest_downloads, "generic downloads"),
    (guest_auth, "generic authentication"),
    (guest_legacy, "legacy WebKit adapter"),
):
    forbid(text, "bundleIdentifier", label)
    forbid(text, "tauri-app", label)
require(host_core, '/System/Library/Frameworks/WebKit.framework/WebKit', "native host")
require(host_core, 'NSClassFromString(@"WKWebView")', "native host")
require(registry, 'add("web", "WebKit", "@rpath/MosaicAppKitCompat.framework/MosaicAppKitCompat"',
        "shim registry")

# New main makes runner transport identity strict. Hosted WebKit creation must
# bind to that same slot+generation lease and may not restore a shared fallback.
require(host_config, "MOSAICRunnerTransportKeyParse", "slot-bound WebKit create")
require(host_config, "MOSAICRunnerAppGroupForInputKey", "slot app-group WebKit create")
forbid(host_config, "group.dev.mosaic.shared", "slot-bound WebKit create")

# Creation metadata is deterministic and applied before native init.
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

# Core lifecycle/Rust contracts remain reusable rather than becoming the WebKit
# architecture themselves.
require(guest_edges, "strongToWeakObjectsMapTable", "guest lifetime")
require(guest_edges, "webView:didCommitNavigation:", "didCommit")
require(guest_edges, "webView:decidePolicyForNavigationResponse:decisionHandler:",
        "response policy")
require(guest_edges, "webViewWebContentProcessDidTerminate:", "process termination")
require(guest_edges, 'sel_registerName("activate")', "modern NSApplication activation")

# UI delegate forwarding must stay asynchronous, bounded and native-backed.
for selector in (
    "runJavaScriptAlertPanelWithMessage",
    "runJavaScriptConfirmPanelWithMessage",
    "runJavaScriptTextInputPanelWithPrompt",
    "requestMediaCapturePermissionForOrigin",
):
    require(guest_ui, selector, "guest WKUIDelegate")
    require(host_ui, selector, "host WKUIDelegate")
require(host_ui, "MosaicHostedUIDecisionTimeout", "bounded UI callbacks")
require(host_ui, 'setUIDelegate:', "native UI delegate")

# Modern JavaScript must execute in native content worlds and support reply IPC.
for token in (
    "WKContentWorld",
    "addScriptMessageHandlerWithReply",
    "callAsyncJavaScript",
    "evaluateJavaScriptInWorld",
    "scriptMessageReply",
):
    require(guest_modern_js, token, "guest modern JavaScript")
    require(host_modern_js, token, "host modern JavaScript")
require(host_modern_js, "NSClassFromString(@\"WKContentWorld\")", "native content worlds")
require(host_modern_js, "non-main WKFrameInfo targeting", "explicit frame fail-closed")

# Downloads are native but destination writes stay inside the generation app
# group until the guest commits the completed file to its selected path.
for token in (
    "webViewDownloadBegan",
    "downloadDelegateAttached",
    "webViewDownloadDestination",
    "downloadDestinationDecision",
    "webViewDownloadFinished",
    "webViewDownloadFailed",
):
    require(guest_downloads, token, "guest download bridge")
    require(host_downloads, token, "host download bridge")
require(guest_downloads, "webview-downloads", "guest download staging")
require(host_downloads, "webview-downloads", "host download staging")
require(host_downloads, "MOSAICRunnerAppGroupForInputKey", "slot-bound download staging")
forbid(host_downloads, "NSHomeDirectory", "host must not target guest-private paths")

# Serializable HTTP auth can cross the bridge. Opaque trust and client identity
# challenges must remain native rather than fabricating security material.
require(guest_auth, "webViewAuthenticationChallenge", "guest auth bridge")
require(host_auth, "webViewAuthenticationChallenge", "host auth bridge")
require(host_auth, "NSURLAuthenticationMethodServerTrust", "native server trust")
require(host_auth, "NSURLAuthenticationMethodClientCertificate", "native client certificates")
require(host_auth, "perform default handling for opaque security material", "opaque auth fallback")

# WebKit1 is an ABI adapter only: deprecated WebView/WebFrame must route through
# the same hosted WKWebView and never create a second engine.
for token in ("@interface WebView", "@interface WebFrame", "WKWebViewConfiguration",
              "mosaicHostedWebView", "stringByEvaluatingJavaScriptFromString"):
    require(guest_legacy, token, "legacy WebKit adapter")
forbid(guest_legacy, "WebKit.framework/WebKit", "legacy adapter browser duplication")

# Cookie/browsing state remains backed by the exact host WKWebsiteDataStore.
for token in ("cookieGetAll", "cookieSet", "cookieDelete", "dataStoreClear"):
    require(guest_store, token, "guest native data-store proxy")
    require(host_store, token, "host native data-store provider")
require(host_store, "websiteDataStore", "native WKWebsiteDataStore")
require(host_store, "httpCookieStore", "native WKHTTPCookieStore")
require(host_store, "webview-sidecars", "bounded cookie sidecar")

# Wry is still a valuable edge-case fixture: it waits synchronously for some
# Cocoa callbacks while pumping NSRunLoop, so the generic control lane must
# remain serviceable during those waits.
require(rust_runloop, "acceptInputForMode:beforeDate:", "Rust blocking run loop")
if rust_runloop.count("MosaicPollInputEvents();") < 2:
    raise AssertionError("Rust blocking run loop must poll before and after the bounded wait")

print("hosted system-WebKit architecture contract: OK")
