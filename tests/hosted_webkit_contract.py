#!/usr/bin/env python3
"""Structural guardrails for Mosaic's hosted system-WebKit compatibility path."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GUEST_ROOT = Path("src/compatibility/shims/ios/appkit")
HOST_ROOT = Path("apps/mobile-host/src/ui/guest/webkit")
HOST_INCLUDE = Path("apps/mobile-host/include/ui/guest/webkit")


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


guest = read(GUEST_ROOT / "MosaicHostedWebKit.inc")
guest_core = read(GUEST_ROOT / "MosaicHostedWebKitCore.inc")
guest_config = read(GUEST_ROOT / "MosaicHostedWebKitConfiguration.inc")
guest_shared_store = read(GUEST_ROOT / "MosaicHostedWebKitSharedDataStore.inc")
guest_process_pool = read(GUEST_ROOT / "MosaicHostedWebKitProcessPool.inc")
guest_new_windows = read(GUEST_ROOT / "MosaicHostedWebKitNewWindows.inc")
guest_modern_js = read(GUEST_ROOT / "MosaicHostedWebKitModernJavaScript.inc")
guest_frames = read(GUEST_ROOT / "MosaicHostedWebKitFrameSnapshots.inc")
guest_downloads = read(GUEST_ROOT / "MosaicHostedWebKitDownloads.inc")
guest_download_resume = read(GUEST_ROOT / "MosaicHostedWebKitDownloadResume.inc")
guest_upload = read(GUEST_ROOT / "MosaicHostedWebKitFileUpload.inc")
guest_rules = read(GUEST_ROOT / "MosaicHostedWebKitContentRules.inc")
guest_artifacts = read(GUEST_ROOT / "MosaicHostedWebKitArtifacts.inc")
guest_auth = read(GUEST_ROOT / "MosaicHostedWebKitAuthentication.inc")
guest_legacy = read(GUEST_ROOT / "MosaicLegacyWebKitAdapter.inc")
guest_ordering = read(GUEST_ROOT / "MosaicHostedWebKitOrdering.inc")
rust_runloop = read(GUEST_ROOT / "MosaicRustBlockingRunLoop.inc")

host = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebView.inc")
host_header = read(HOST_INCLUDE / "MosaicGuestConsoleController+HostedWebView.h")
host_module = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebView.mm")
host_core = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewCore.inc")
host_edges = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewEdgeCases.inc")
host_config = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewConfiguration.inc")
host_new_windows = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewNewWindows.inc")
host_modern_js = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewModernJavaScript.inc")
host_frames = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewFrameSnapshots.inc")
host_downloads = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewDownloads.inc")
host_download_resume = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewDownloadResume.inc")
host_upload = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewFileUpload.inc")
host_rules = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewContentRules.inc")
host_artifacts = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewArtifacts.inc")
host_auth = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewAuthentication.inc")
host_barrier = read(HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewConstructionBarrier.inc")
live_console = read("apps/mobile-host/src/ui/guest/console/MosaicGuestConsoleController+LiveConsole.mm")
ui_manifest = read("apps/mobile-host/cmake/sources/UI.cmake")
registry = read("src/compatibility/src/ShimRegistry.cpp")

# PR #27 layout is authoritative. WebKit must not regress to mobile-host root.
legacy_root = ROOT / "apps/mobile-host"
legacy = list(legacy_root.glob("MosaicGuestConsoleController+HostedWebView*"))
legacy += list(legacy_root.glob("MosaicGuestConsoleController+LiveConsole.mm"))
if legacy:
    raise AssertionError(f"legacy mobile-host WebKit paths returned: {legacy}")

for obsolete in (
    GUEST_ROOT / "MosaicHostedWebKitDataStoreModes.inc",
    HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewDataStoreModes.inc",
    HOST_ROOT / "MosaicGuestConsoleController+HostedWebViewCoreHardening.inc",
):
    if ROOT.joinpath(obsolete).exists():
        raise AssertionError(f"obsolete hosted WebKit layer returned: {obsolete}")

# Core composition: one guest facade and one separately compiled native provider.
for token in (
    "MosaicHostedWebKitCore.inc",
    "MosaicHostedWebKitFrameSnapshots.inc",
    "MosaicHostedWebKitSharedDataStore.inc",
    "MosaicHostedWebKitProcessPool.inc",
    "MosaicHostedWebKitNewWindows.inc",
    "MosaicHostedWebKitDownloadResume.inc",
    "MosaicLegacyWebKitAdapter.inc",
    "MosaicRustBlockingRunLoop.inc",
):
    require(guest, token, "guest composition")
for token in (
    "MosaicGuestConsoleController+HostedWebViewCore.inc",
    "MosaicGuestConsoleController+HostedWebViewFrameSnapshots.inc",
    "MosaicGuestConsoleController+HostedWebViewNewWindows.inc",
    "MosaicGuestConsoleController+HostedWebViewDownloadResume.inc",
    "MosaicGuestConsoleController+HostedWebViewConstructionBarrier.inc",
):
    require(host, token, "host composition")
forbid(host, "HostedWebViewCoreHardening.inc", "single authoritative host core")

require(ui_manifest, "src/ui/guest/webkit/MosaicGuestConsoleController+HostedWebView.mm",
        "mobile-host UI manifest")
require(live_console, '#import "MosaicGuestConsoleController+HostedWebView.h"', "live console")
require(live_console, "MOSAICConsumeHostedWebViewRunnerLine", "live console")
forbid(live_console, "HostedWebView.inc", "live-console implementation isolation")
require(host_header, "MOSAICConsumeHostedWebViewRunnerLine", "provider API")
require(host_module, 'MOSAICHostedWebViewMarker = @"__MOSAIC_WEBVIEW__"', "provider parser")

# Native WebKit exists only in the host. The guest is ABI/callback state only.
all_guest = "\n".join(
    p.read_text(encoding="utf-8")
    for p in (ROOT / GUEST_ROOT).glob("MosaicHostedWebKit*.inc")
)
forbid(all_guest, '#import <WebKit/', "guest browser-engine ownership")
forbid(all_guest, "/System/Library/Frameworks/WebKit.framework/WebKit",
       "guest browser-engine ownership")
require(host_core, '/System/Library/Frameworks/WebKit.framework/WebKit', "native host")
require(host_core, 'NSClassFromString(@"WKWebView")', "native host")
require(registry, 'add("web", "WebKit", "@rpath/MosaicWebKitCompat.framework/MosaicWebKitCompat"',
        "shim registry")

# Transport is lease-only on both sides. No PID identity and no shared fallback.
forbid(guest_core, "pid-%d", "guest runner identity")
require(guest_core, 'getenv("MOSAIC_GUEST_FRAME_KEY")', "guest runner lease")
require(guest_core, "if (inputKey.length == 0) return;", "guest publish fail-closed")
require(guest_core, "expectedKey.length == 0 || suppliedKey.length == 0",
        "guest callback fail-closed")
all_host = "\n".join(
    p.read_text(encoding="utf-8")
    for p in (ROOT / HOST_ROOT).glob("MosaicGuestConsoleController+HostedWebView*.inc")
)
forbid(all_host, "group.dev.mosaic.shared", "host runner identity")
require(host_core, "MOSAICRunnerAppGroupForInputKey(safeKey)", "strict core sidecar")
require(host_config, "MOSAICRunnerTransportKeyParse", "slot-bound creation")

# Configuration is pre-init and transactional.
require(guest_ordering, "webViewConstructionComplete", "guest construction barrier")
require(host_barrier, "webViewConstructionComplete", "host construction barrier")
forbid(host_barrier, "dispatch_after", "construction barrier timing")
for token in (
    "webViewConfiguration", "dataStore", "elementFullscreenEnabled",
    "mediaTypesRequiringUserActionForPlayback", "limitsNavigationsToAppBoundDomains",
    "developerExtrasEnabled", "inactiveSchedulingPolicy", "processPoolID",
):
    require(guest_config, token, "guest creation envelope")
    require(host_config, token, "host creation envelope")
require(host_config, 'NSClassFromString(@"WKProcessPool")', "native process pool")
require(host_config, "setProcessPool:", "native process-pool setter")
require(host_config, 'stringWithFormat:@"%@/%@", inputKey, poolID', "process-pool lease cache")
forbid(host_config, "dispatch_after", "creation configuration timing")

# One data store may serve parent + child WebViews without routing to stale state.
for token in (
    "NSMutableOrderedSet", "MosaicHostedNewestLiveAttachment",
    "mosaic_sharedDataStoreWebViewID", "mosaic_sharedCookieWebViewID",
):
    require(guest_shared_store, token, "shared data-store routing")

# Child WebViews use WebKit's exact native target configuration through a one-shot
# generation-bound token and the same materializer as ordinary WebViews.
for token in ("webViewUICreateWindow", "configurationToken", "hostConfigurationToken"):
    require(guest_new_windows, token, "guest child-window bridge")
    require(host_new_windows, token, "host child-window bridge")
require(host_new_windows, "MosaicHostedNewWindowDecisionTimeout = 5.0", "bounded child window")
require(host_new_windows, "MosaicHostedMaterializeNativeWebViewWithConfiguration",
        "shared child materializer")
require(guest_new_windows, "configuration.processPool = source.processPool",
        "child process-pool inheritance")

# WKFrameInfo is a transient WebKit snapshot, not a Mosaic logical-frame model.
# The exact native snapshot is retained behind an opaque bounded token and is
# passed back to WebKit for frame-targeted JS; WebKit remains authoritative for
# javaScriptInvalidFrameTarget when navigation makes that snapshot stale.
for token in (
    "mosaicFrameToken", "frameToken", "sourceFrame", "targetFrame",
    "evaluateJavaScript:inFrame:inContentWorld:completionHandler:",
    "callAsyncJavaScript:arguments:inFrame:inContentWorld:completionHandler:",
):
    require(guest_frames, token, "guest frame snapshots")
for token in (
    "MosaicHostedFrameSnapshotLimit = 256", "MosaicHostedRetainFrameSnapshot",
    "MosaicHostedNativeFrameSnapshot", "frameToken", "sourceFrame", "targetFrame",
    "MosaicHostedFrameSnapshotPayload",
    "evaluateJavaScript:inFrame:inContentWorld:completionHandler:",
    "callAsyncJavaScript:arguments:inFrame:inContentWorld:completionHandler:",
):
    require(host_frames, token, "host frame snapshots")
forbid(guest_frames, "frameURL", "frame identity must not be URL-based")
require(host_frames, "not a logical frame across callbacks", "transient frame semantics")
require(host_frames, "MosaicHostedSendInvalidFrameResult", "evicted frame fail-closed")
require(host_frames, "MosaicHostedArmDecisionFallback", "frame-aware navigation fallback")
require(host_frames, "shouldPerformDownload", "frame-aware navigation download semantics")
require(host_frames,
        "webView:decidePolicyForNavigationAction:decisionHandler:",
        "frame-aware native navigation delegate")
forbid(host_frames, "mosaic_frameSnapshotDecideNavigationAction",
       "navigation manager must have one owner")
require(host_edges, "mosaic_decideNavigationAction", "authoritative navigation manager")

# Modern JS stays native. The old frameURL record remains only as a fail-closed
# compatibility path; current guest calls use frameToken through the snapshot bridge.
for token in ("WKContentWorld", "addScriptMessageHandlerWithReply", "callAsyncJavaScript"):
    require(guest_modern_js, token, "guest modern JavaScript")
    require(host_modern_js, token, "host modern JavaScript")
require(host_modern_js, "non-main WKFrameInfo targeting requires a live native frame identity",
        "legacy frameURL fail-closed")

# Large download resume data must not be silently truncated at the inline limit.
for token in ("webViewDownloadBegan", "webViewDownloadDestination", "webViewDownloadFinished"):
    require(guest_downloads, token, "guest downloads")
    require(host_downloads, token, "host downloads")
for token in ("webview-download-resume", "resumeSidecar", "resumeLength"):
    require(guest_download_resume, token, "guest download resume")
    require(host_download_resume, token, "host download resume")
require(host_download_resume, "MOSAICRunnerAppGroupForInputKey", "resume sidecar lease")

# Generic WebKit services are forwarded to native WebKit rather than reimplemented.
for guest_text, host_text, tokens, label in (
    (guest_upload, host_upload, ("runOpenPanelWithParameters", "webview-uploads"), "upload"),
    (guest_rules, host_rules, ("WKContentRuleListStore", "compileContentRuleList"), "content rules"),
    (guest_artifacts, host_artifacts, ("createPDF", "createWebArchive"), "artifacts"),
    (guest_auth, host_auth, ("webViewAuthenticationChallenge", "NSURLAuthenticationMethodServerTrust"), "auth"),
):
    for token in tokens:
        require(guest_text, token, f"guest {label}")
        require(host_text, token, f"host {label}")
forbid(host_upload, "NSHomeDirectory", "host upload private-path access")

# Legacy WebKit is only an adapter over the same hosted WKWebView.
for token in ("@interface WebView", "@interface WebFrame", "mosaicHostedWebView",
              "stringByEvaluatingJavaScriptFromString"):
    require(guest_legacy, token, "legacy WebKit adapter")

# Wry is a useful run-loop stress fixture, not an application-specific branch.
require(rust_runloop, "acceptInputForMode:beforeDate:", "Rust blocking run loop")
if rust_runloop.count("MosaicPollInputEvents();") < 2:
    raise AssertionError("Rust blocking run loop must poll before and after the bounded wait")
for text, label in ((guest, "guest composition"), (host, "host composition")):
    forbid(text, "bundleIdentifier", label)
    forbid(text, "tauri-app", label)

print("hosted system-WebKit architecture contract: OK")
