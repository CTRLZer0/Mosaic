#!/usr/bin/env python3
"""Guardrails for Hosted WebKit integration with Mosaic's current mobile-host presentation."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HOST = ROOT / "apps/mobile-host/src/ui/guest/webkit"
CONSOLE = ROOT / "apps/mobile-host/src/ui/guest/console"


def read(path: Path) -> str:
    if not path.is_file():
        raise AssertionError(f"missing hosted WebKit presentation contract: {path.relative_to(ROOT)}")
    return path.read_text(encoding="utf-8")


def require(text: str, token: str, label: str) -> None:
    if token not in text:
        raise AssertionError(f"{label}: missing {token!r}")


def forbid(text: str, token: str, label: str) -> None:
    if token in text:
        raise AssertionError(f"{label}: forbidden {token!r}")


composition = read(HOST / "MosaicGuestConsoleController+HostedWebView.inc")
presentation = read(HOST / "MosaicGuestConsoleController+HostedWebViewPresentation.inc")
configuration = read(HOST / "MosaicGuestConsoleController+HostedWebViewConfiguration.inc")
qt_windows = read(CONSOLE / "MosaicGuestConsoleController+QtWindows.mm")
controller = read(CONSOLE / "MosaicGuestConsoleController.mm")

# Historical PRs are not an architectural dependency. Current main does not
# expose a generic AppKit/native-child WindowServer API, so Hosted WebKit must
# not grow one privately inside this feature branch.
for relative in (
    "src/compatibility/shims/ios/appkit/MosaicAppKitWindowServerBridge.inc",
    "src/compatibility/shims/ios/appkit/MosaicHostedWebKitWindowOwnership.inc",
    "apps/mobile-host/include/ui/guest/windowing/MosaicGuestConsoleController+NativeViews.h",
    "apps/mobile-host/src/ui/guest/windowing/MosaicGuestConsoleController+NativeViews.mm",
):
    path = ROOT / relative
    if path.exists():
        raise AssertionError(f"current-main boundary: speculative WindowServer layer returned: {relative}")

# Hosted WebKit must use the same guest canvas that current main already uses.
require(composition, "MosaicGuestConsoleController+HostedWebViewPresentation.inc",
        "host composition")
for token in ("guestSurfaceView", "guestCanvasView", "MosaicHostedActivateGuestCanvas"):
    require(presentation, token, "shared presentation container")
require(controller, "[self.guestSurfaceView addSubview:self.guestCanvasView]",
        "authoritative guest canvas")
forbid(presentation, "manager.owner.view insertSubview", "parallel root presentation")
forbid(presentation, "owner.view insertSubview", "parallel root presentation")

# Construction and mounting have separate owners. The materializer creates the
# native WKWebView and registers state, but only Presentation may attach it to a
# UIKit hierarchy or change presentation chrome.
require(configuration, "manager.states[webViewID] = state;", "materialized state registration")
require(configuration, "state.fillsHostView ? CGRectZero", "detached fullscreen construction")
for token in (
    "manager.owner.view insertSubview",
    "owner.view insertSubview",
    "consoleView.hidden",
    "guestSurfaceView.hidden",
):
    forbid(configuration, token, "materializer presentation side effect")

# Geometry must reuse the mapper that exists in current main. WebKit may retain
# its own child-local rectangle, but it must not implement a second scale/aspect
# formula or mutate WindowServer state.
require(qt_windows, "mosaic_qtHostFrameForLogicalFrame", "current-main geometry")
for token in (
    "MOSAICHostedWebViewPresentationMetadata",
    "logicalFrame",
    "MosaicHostedObserveLogicalScreenSize",
    "mosaic_qtHostFrameForLogicalFrame:metadata.logicalFrame",
    "screenSize:logicalScreenSize",
):
    require(presentation, token, "shared guest-to-host geometry")
require(presentation, "hostFrame = canvas.bounds;", "fullscreen canvas geometry")
forbid(presentation, "MIN(bounds.width", "duplicated scaling formula")
forbid(presentation, "MAX(bounds.width", "duplicated scaling formula")
forbid(presentation, "WindowMutation", "WebKit-owned WindowServer mutation")
forbid(presentation, "createWindow(", "WebKit-owned WindowServer window")

# The controller starts with a historical 1400x900 fallback. Hosted WebKit may
# accept logical size only from real current-main producers: visible AppKit UI
# state, or QPA/Metal after they have promoted guestLogicalSize.
require(presentation,
        "return context.hasLogicalScreenSize ? context.logicalScreenSize : CGSizeZero;",
        "no implicit logical-screen fallback")
for token in (
    "mosaic_webkitPresentGuestState",
    "[state[@\"width\"] doubleValue]",
    "[state[@\"height\"] doubleValue]",
    "MosaicHostedObserveLogicalScreenSize(",
    "!self.guestImageView.hidden || !self.guestMetalView.hidden",
):
    require(presentation, token, "real logical-size producers")
for token in (
    "self.states.count == 1",
    "fabs(CGRectGetMinX",
    "fabs(CGRectGetMinY",
    "metadata.logicalFrame.size",
    "CGSizeMake(1400",
):
    forbid(presentation, token, "synthetic WebKit screen bootstrap")

# Without a real logical size, an embedded WebView must not remain mounted on
# the controller root using guest coordinates as UIKit coordinates.
require(presentation, "[state.webView removeFromSuperview];\n            return NO;",
        "fail-closed unresolved geometry")

# Rotation, split view and host resizing chain after the current WindowServer
# layout instead of adding another viewDidLayoutSubviews owner.
for token in (
    "mosaic_layoutFromWindowServer",
    "mosaic_webkitLayoutFromWindowServer",
    "method_exchangeImplementations(currentLayout, replacementLayout)",
):
    require(presentation, token, "shared layout lifecycle")
forbid(presentation, "viewDidLayoutSubviews", "parallel layout owner")

# WKWebView keeps UIKit input ownership. If QPA/Metal is active, current main's
# existing overlay remains authoritative; this PR must not patch TouchInputEngine
# or add a WebKit-specific passthrough/hit-test model.
require(presentation, "state.webView.userInteractionEnabled = YES;", "native WebKit input")
forbid(presentation, "layer.zPosition", "parallel cross-family z-order")
forbid(presentation, "bringSubviewToFront", "stealing current-main overlay order")
forbid(presentation, "passthroughHandler", "parallel input routing")
require(presentation, "[canvas insertSubview:state.webView atIndex:0];",
        "conservative unordered WebKit placement")
forbid(presentation, "[canvas addSubview:state.webView];",
       "implicit front-most cross-family ordering")

# AppKit guest-state presentation rebuilds guestCanvasView. Hosted WebKit must
# restore its native views after that existing pass, using the already-associated
# manager rather than constructing another presentation runtime.
require(presentation, "[self mosaic_webkitPresentGuestState:state];",
        "current AppKit presenter first")
require(presentation, "objc_getAssociatedObject(self, MosaicHostedWebViewManagerKey)",
        "layout manager reuse")

print("hosted system-WebKit presentation contract: OK")
