#!/usr/bin/env python3
"""Guardrails for Hosted WebKit integration with Mosaic's WindowServer presentation hierarchy."""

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
qt_windows = read(CONSOLE / "MosaicGuestConsoleController+QtWindows.mm")
controller = read(CONSOLE / "MosaicGuestConsoleController.mm")

# Hosted WebKit must participate in the existing guest presentation container,
# not mount an independent fullscreen view on the controller root.
require(composition, "MosaicGuestConsoleController+HostedWebViewPresentation.inc",
        "host composition")
for token in ("guestSurfaceView", "guestCanvasView", "MosaicHostedActivateGuestCanvas"):
    require(presentation, token, "shared presentation container")
require(controller, "[self.guestSurfaceView addSubview:self.guestCanvasView]",
        "authoritative guest canvas")
forbid(presentation, "manager.owner.view insertSubview", "parallel root presentation")
forbid(presentation, "owner.view insertSubview", "parallel root presentation")

# Geometry has one owner. Hosted WebKit stores the guest-logical rectangle and
# asks WindowServer's existing mapper for the derived UIKit rectangle.
require(qt_windows, "mosaic_qtHostFrameForLogicalFrame", "WindowServer geometry")
for token in (
    "MosaicHostedWebViewPresentationMetadata",
    "MOSAICHostedWebViewPresentationContext",
    "logicalFrame",
    "logicalScreenSize",
    "mosaic_qtHostFrameForLogicalFrame:metadata.logicalFrame",
    "screenSize:screenSize",
):
    require(presentation, token, "shared guest-to-host geometry")
require(presentation, "if (state.fillsHostView) return canvas.bounds;",
        "fullscreen canvas geometry")
require(presentation, "return CGSizeZero;", "no synthetic logical-screen fallback")
forbid(presentation, "MIN(bounds.width", "duplicated scaling formula")
forbid(presentation, "MAX(bounds.width", "duplicated scaling formula")
forbid(presentation, "CGSizeMake(1400", "fallback logical screen duplication")
forbid(presentation, "return owner.guestLogicalSize", "historical fallback reuse")

# AppKit's normal state presenter knows the real guest dimensions but rebuilds
# guestCanvasView. Hosted WebKit must capture those dimensions and restore its
# native views in the same call instead of depending on a later layout tick.
for token in (
    "mosaic_webkitPresentGuestState",
    "[state[@\"width\"] doubleValue]",
    "[state[@\"height\"] doubleValue]",
    "MosaicHostedRememberLogicalSize(manager, logicalSize)",
    "method_exchangeImplementations(currentState, replacementState)",
):
    require(presentation, token, "AppKit state integration")

# A WebKit-only root view may be the first source of logical dimensions. This
# must be explicit and bounded to a single origin-aligned root, not inherited
# accidentally from MosaicGuestConsoleController's historical 1400x900 default.
for token in (
    "self.states.count == 1",
    "fabs(CGRectGetMinX(metadata.logicalFrame)) <= 1.0",
    "fabs(CGRectGetMinY(metadata.logicalFrame)) <= 1.0",
    "MosaicHostedRememberLogicalSize(self, metadata.logicalFrame.size)",
):
    require(presentation, token, "WebKit root logical-size bootstrap")

# Rotation, split view and host resizing must be driven by the WindowServer
# layout pass instead of a competing viewDidLayoutSubviews override.
for token in (
    "mosaic_layoutFromWindowServer",
    "mosaic_webkitLayoutFromWindowServer",
    "method_exchangeImplementations(currentLayout, replacementLayout)",
):
    require(presentation, token, "shared layout lifecycle")
forbid(presentation, "viewDidLayoutSubviews", "parallel layout owner")

# WKWebView keeps UIKit input ownership. Surface-backed windows retain their
# own existing overlay authority when present; WebKit must not invent a second
# cross-family z-order or forward native touches through MosaicGuestInputView.
require(presentation, "state.webView.userInteractionEnabled = YES;", "native WebKit input")
forbid(presentation, "layer.zPosition", "parallel cross-family z-order")
forbid(presentation, "bringSubviewToFront", "stealing WindowServer overlay order")
forbid(presentation, "guestImageView.userInteractionEnabled = NO", "stealing surface input")

# Until Mosaic has an explicit cross-family view ordering model, reattaching a
# hosted WKWebView must be conservative: keep it behind pre-existing AppKit,
# WindowServer and input siblings rather than making addSubview's implicit
# front-most order part of the compatibility ABI.
require(presentation, "[canvas insertSubview:state.webView atIndex:0];",
        "conservative unordered WebKit placement")
forbid(presentation, "[canvas addSubview:state.webView];",
       "implicit front-most cross-family ordering")

# The WebKit provider should reuse the already-associated manager during host
# relayout rather than constructing a new runtime state as a side effect.
require(presentation, "objc_getAssociatedObject(self, MosaicHostedWebViewManagerKey)",
        "layout manager reuse")

print("hosted system-WebKit presentation contract: OK")
