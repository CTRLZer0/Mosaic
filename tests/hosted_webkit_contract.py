#!/usr/bin/env python3
"""Structural guardrails for Mosaic's hosted system-WebKit compatibility path."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HOST_ROOT = Path("apps/mobile-host/src/ui/guest/webkit")
HOST_INCLUDE = Path("apps/mobile-host/include/ui/guest/webkit")
LIVE_CONSOLE = Path("apps/mobile-host/src/ui/guest/console/MosaicGuestConsoleController+LiveConsole.mm")
UI_MANIFEST = Path("apps/mobile-host/cmake/sources/UI.cmake")


def read(relative: Path | str) -> str:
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
guest_cookie_advanced = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitCookieAdvanced.inc")
guest_website_data = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitWebsiteData.inc")
guest_ui = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitUIDelegate.inc")
guest_upload = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitFileUpload.inc")
guest_modern_js = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitModernJavaScript.inc")
guest_ordering = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitOrdering.inc")
guest_downloads = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitDownloads.inc")
guest_auth = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitAuthentication.inc")
guest_find = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitFind.inc")
guest_rules = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitContentRules.inc")
guest_artifacts = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitArtifacts.inc")
guest_legacy = read("src/compatibility/shims/ios/appkit/MosaicLegacyWebKitAdapter.inc")
guest_config = read("src/compatibility/shims/ios/appkit/MosaicHostedWebKitConfiguration.inc")
rust_runloop = read("src/compatibility/shims/ios/appkit/MosaicRustBlockingRunLoop.inc")

host = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebView.inc")
host_header = read(HOST_INCLUDE / "MosaicGuestConsoleController+HostedWebView.h")
host_module = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebView.mm")
host_core = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewCore.inc")
host_edges = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewEdgeCases.inc")
host_store = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewCookies.inc")
host_cookie_advanced = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewCookieAdvanced.inc")
host_website_data = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewWebsiteData.inc")
host_ui = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewUIDelegate.inc")
host_upload = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewFileUpload.inc")
host_modern_js = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewModernJavaScript.inc")
host_modern_ordering = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewModernOrdering.inc")
host_downloads = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewDownloads.inc")
host_auth = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewAuthentication.inc")
host_find = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewFind.inc")
host_rules = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewContentRules.inc")
host_artifacts = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewArtifacts.inc")
host_config = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewConfiguration.inc")
host_barrier = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewConstructionBarrier.inc")
live_console = read(LIVE_CONSOLE)
ui_manifest = read(UI_MANIFEST)
registry = read("src/compatibility/src/ShimRegistry.cpp")

# PR #27 modularized mobile-host. Hosted WebKit must remain in that layout and
# may not recreate the pre-refactor root-level source/header placement.
legacy_mobile_root = ROOT / "apps/mobile-host"
legacy_paths = list(legacy_mobile_root.glob("MosaicGuestConsoleController+HostedWebView*"))
legacy_paths += list(legacy_mobile_root.glob("MosaicGuestConsoleController+LiveConsole.mm"))
if legacy_paths:
    raise AssertionError(f"legacy mobile-host WebKit paths returned: {legacy_paths}")

for obsolete in (
    "src/compatibility/shims/ios/appkit/MosaicHostedWebKitDataStoreModes.inc",
    str(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewDataStoreModes.inc"),
):
    if ROOT.joinpath(obsolete).exists():
        raise AssertionError(f"obsolete hosted WebKit mode bridge returned: {obsolete}")

for token in (
    "MosaicHostedWebKitCore.inc",
    "MosaicHostedWebKitEdgeCases.inc",
    "MosaicHostedWebKitCookies.inc",
    "MosaicHostedWebKitCookieAdvanced.inc",
    "MosaicHostedWebKitWebsiteData.inc",
    "MosaicHostedWebKitUIDelegate.inc",
    "MosaicHostedWebKitFileUpload.inc",
    "MosaicHostedWebKitModernJavaScript.inc",
    "MosaicHostedWebKitOrdering.inc",
    "MosaicHostedWebKitDownloads.inc",
    "MosaicHostedWebKitAuthentication.inc",
    "MosaicHostedWebKitFind.inc",
    "MosaicHostedWebKitContentRules.inc",
    "MosaicHostedWebKitArtifacts.inc",
    "MosaicLegacyWebKitAdapter.inc",
    "MosaicHostedWebKitConfiguration.inc",
    "MosaicRustBlockingRunLoop.inc",
):
    require(guest, token, "guest composition")

for token in (
    "MosaicGuestConsoleController+HostedWebViewCore.inc",
    "MosaicGuestConsoleController+HostedWebViewEdgeCases.inc",
    "MosaicGuestConsoleController+HostedWebViewCookies.inc",
    "MosaicGuestConsoleController+HostedWebViewCookieAdvanced.inc",
    "MosaicGuestConsoleController+HostedWebViewWebsiteData.inc",
    "MosaicGuestConsoleController+HostedWebViewUIDelegate.inc",
    "MosaicGuestConsoleController+HostedWebViewFileUpload.inc",
    "MosaicGuestConsoleController+HostedWebViewModernJavaScript.inc",
    "MosaicGuestConsoleController+HostedWebViewModernOrdering.inc",
    "MosaicGuestConsoleController+HostedWebViewDownloads.inc",
    "MosaicGuestConsoleController+HostedWebViewAuthentication.inc",
    "MosaicGuestConsoleController+HostedWebViewFind.inc",
    "MosaicGuestConsoleController+HostedWebViewContentRules.inc",
    "MosaicGuestConsoleController+HostedWebViewArtifacts.inc",
    "MosaicGuestConsoleController+HostedWebViewConfiguration.inc",
    "MosaicGuestConsoleController+HostedWebViewConstructionBarrier.inc",
):
    require(host, token, "host composition")

require(ui_manifest, "src/ui/guest/webkit/MosaicGuestConsoleController+HostedWebView.mm",
        "modular mobile-host UI manifest")
require(live_console, '#import "MosaicGuestConsoleController+HostedWebView.h"', "live console")
require(live_console, "MOSAICConsumeHostedWebViewRunnerLine", "live console")
forbid(live_console, "HostedWebView.inc", "live console implementation isolation")
require(host_header, "MOSAICConsumeHostedWebViewRunnerLine", "provider API")
require(host_module, 'MOSAICHostedWebViewMarker = @"__MOSAIC_WEBVIEW__"', "provider parser")

# The guest must never load the browser engine. Only the mobile host owns a real
# native iPadOS WKWebView.
for text, label in (
    (guest, "guest wrapper"), (guest_core, "guest core"), (guest_edges, "guest edges"),
    (guest_store, "guest store"), (guest_cookie_advanced, "guest advanced cookies"),
    (guest_website_data, "guest website data"), (guest_ui, "guest UI"),
    (guest_upload, "guest upload"), (guest_modern_js, "guest modern JS"),
    (guest_downloads, "guest downloads"), (guest_auth, "guest auth"),
    (guest_find, "guest find"), (guest_rules, "guest rules"),
    (guest_artifacts, "guest artifacts"), (guest_legacy, "guest legacy"),
    (guest_config, "guest configuration"),
):
    forbid(text, '#import <WebKit/', label)
    forbid(text, '/System/Library/Frameworks/WebKit.framework/WebKit', label)
require(host_core, '/System/Library/Frameworks/WebKit.framework/WebKit', "native host")
require(host_core, 'NSClassFromString(@"WKWebView")', "native host")
require(registry, 'add("web", "WebKit", "@rpath/MosaicAppKitCompat.framework/MosaicAppKitCompat"',
        "shim registry")

# Every host-side transport path must remain slot+generation bound. There is no
# process-global app-group fallback.
all_host = "\n".join((host, host_core, host_edges, host_store, host_cookie_advanced,
                       host_website_data, host_ui, host_upload, host_modern_js,
                       host_modern_ordering, host_downloads, host_auth, host_find,
                       host_rules, host_artifacts, host_config, host_barrier))
forbid(all_host, "group.dev.mosaic.shared", "slot-bound hosted WebKit")
require(host_config, "MOSAICRunnerTransportKeyParse", "slot-bound WebKit create")
require(host_config, "MOSAICRunnerAppGroupForInputKey", "slot app-group WebKit create")
require(host_store, "MOSAICRunnerAppGroupForInputKey", "slot-bound cookie sidecars")

# Native creation is transactional. Configuration/handlers/rules may be emitted
# during the guest initializer but materialization waits for an explicit barrier.
require(guest_ordering, "webViewConstructionComplete", "guest construction barrier")
require(host_barrier, "webViewConstructionComplete", "host construction barrier")
require(host_barrier, "MosaicHostedConstructionBarriers", "host construction state")
forbid(host_barrier, "dispatch_after", "construction barrier must not be timing-based")
for token in (
    "webViewConfiguration", "dataStore", "elementFullscreenEnabled",
    "mediaTypesRequiringUserActionForPlayback", "limitsNavigationsToAppBoundDomains",
    "developerExtrasEnabled", "inactiveSchedulingPolicy",
):
    require(guest_config, token, "guest creation envelope")
    require(host_config, token, "host creation envelope")
require(host_config, "setWebsiteDataStore:", "pre-init native data store")
require(host_config, "MosaicHostedApplyNativeCreationConfiguration", "pre-init configuration")
forbid(host_config, "dispatch_after", "creation configuration must not be timing-based")

# Modern JavaScript/content worlds execute in native WebKit and reply-capable IPC
# stays generation-bound.
for token in ("WKContentWorld", "addScriptMessageHandlerWithReply", "callAsyncJavaScript",
              "evaluateJavaScriptInWorld", "scriptMessageReply"):
    require(guest_modern_js, token, "guest modern JavaScript")
    require(host_modern_js, token, "host modern JavaScript")
require(host_modern_ordering, "removeScriptMessageHandlerForName:contentWorld:",
        "idempotent content-world replay")

# Generic WebKit services remain native-backed rather than Mosaic implementations.
for guest_text, host_text, tokens, label in (
    (guest_downloads, host_downloads,
     ("webViewDownloadBegan", "webViewDownloadDestination", "webViewDownloadFinished"), "downloads"),
    (guest_auth, host_auth,
     ("webViewAuthenticationChallenge", "NSURLAuthenticationMethodServerTrust"), "authentication"),
    (guest_find, host_find, ("findString", "WKFindResult"), "find-in-page"),
    (guest_rules, host_rules, ("WKContentRuleListStore", "compileContentRuleList"), "content rules"),
    (guest_artifacts, host_artifacts, ("createPDF", "createWebArchive"), "artifacts"),
):
    for token in tokens:
        require(guest_text, token, f"guest {label}")
        require(host_text, token, f"host {label}")

for token in ("addObserver", "cookiesDidChangeInCookieStore", "cookieAcceptPolicy"):
    require(guest_cookie_advanced, token, "guest advanced cookie store")
    require(host_cookie_advanced, token, "host advanced cookie store")
for token in ("WKWebsiteDataRecord", "fetchDataRecords", "removeDataOfTypes"):
    require(guest_website_data, token, "guest website data")
    require(host_website_data, token, "host website data")

# Uploads can use a custom desktop delegate, but files cross only through the
# generation-scoped app-group staging directory. When no custom delegate exists,
# the native iOS picker remains authoritative.
require(guest_upload, "runOpenPanelWithParameters", "guest upload panel")
require(host_upload, "webview-uploads", "host upload staging")
require(host_upload, "respondsToSelector", "native upload capability negotiation")
forbid(host_upload, "NSHomeDirectory", "host upload must not target guest-private paths")

# WebKit1 is an ABI adapter only; it must share the same hosted WKWebView.
for token in ("@interface WebView", "@interface WebFrame", "WKWebViewConfiguration",
              "mosaicHostedWebView", "stringByEvaluatingJavaScriptFromString"):
    require(guest_legacy, token, "legacy WebKit adapter")

# Wry remains a useful stress fixture because it pumps NSRunLoop while waiting
# synchronously for some Objective-C callbacks.
require(rust_runloop, "acceptInputForMode:beforeDate:", "Rust blocking run loop")
if rust_runloop.count("MosaicPollInputEvents();") < 2:
    raise AssertionError("Rust blocking run loop must poll before and after the bounded wait")

print("hosted system-WebKit architecture contract: OK")
