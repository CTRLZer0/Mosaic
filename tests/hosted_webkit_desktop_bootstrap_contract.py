#!/usr/bin/env python3
"""Guardrails for desktop system-WebKit bootstrap contracts used by Wry and peers."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
GUEST = ROOT / "src/compatibility/shims/ios/appkit"
HOST = ROOT / "apps/mobile-host/src/ui/guest/webkit"


def read(path: Path) -> str:
    if not path.is_file():
        raise AssertionError(f"missing desktop WebKit bootstrap contract: {path.relative_to(ROOT)}")
    return path.read_text(encoding="utf-8")


def require(text: str, token: str, label: str) -> None:
    if token not in text:
        raise AssertionError(f"{label}: missing {token!r}")


def forbid(text: str, token: str, label: str) -> None:
    if token in text:
        raise AssertionError(f"{label}: forbidden {token!r}")


guest_composition = read(GUEST / "MosaicHostedWebKit.inc")
modern_color = read(GUEST / "MosaicAppKitModernColor.inc")
guest_background = read(GUEST / "MosaicHostedWebKitBackground.inc")
host_background = read(HOST / "MosaicGuestConsoleController+HostedWebViewBackground.inc")
guest_autoresize = read(GUEST / "MosaicHostedWebKitAutoresizing.inc")
host_autoresize = read(HOST / "MosaicGuestConsoleController+HostedWebViewAutoresizing.inc")
host_composition = read(HOST / "MosaicGuestConsoleController+HostedWebView.inc")
guest_configuration = read(GUEST / "MosaicHostedWebKitConfiguration.inc")
host_configuration = read(HOST / "MosaicGuestConsoleController+HostedWebViewConfiguration.inc")
appkit_core = read(GUEST / "MosaicAppKitCompat.m")
appkit_window = read(GUEST / "MosaicAppKitQtWindow.inc")

# Wry's current macOS bootstrap creates NSColor through the modern sRGB factory.
require(guest_composition, "MosaicAppKitModernColor.inc", "guest composition")
require(modern_color, "colorWithSRGBRed:green:blue:alpha:", "modern NSColor ABI")
require(modern_color, "colorWithCalibratedRed:green:blue:alpha:", "single NSColor implementation")

# The public WKWebView under-page color is transported as typed RGBA and applied
# to native iPadOS WebKit. Do not grow a fake WKWebView drawsBackground API.
for token in ("setUnderPageBackgroundColor", "redComponent", "alphaComponent"):
    require(guest_background, token, "guest under-page background")
for token in ("setUnderPageBackgroundColor:", "UIColor colorWithRed"):
    require(host_background, token, "host under-page background")
forbid(guest_background, "setDrawsBackground", "public WKWebView surface")
forbid(host_background, 'forKey:@"drawsBackground"', "runtime background provider")

# drawsBackground is a WKWebViewConfiguration KVC used before construction by
# Wry. It stays in the explicit pre-init allowlist, never arbitrary guest KVC.
require(guest_configuration, '@[ @"drawsBackground", @"allowsInlineMediaPlayback" ]',
        "guest creation allowlist")
require(host_configuration, '@"drawsBackground"', "host creation allowlist")
require(host_configuration, "allowedConfigurationKeys", "host creation allowlist")

# AppKit and UIKit share the six low autoresizing bits. Wry uses width/height
# flexible masks for main views and MinY margin for child views.
require(guest_composition, "MosaicHostedWebKitAutoresizing.inc", "guest composition")
require(host_composition, "MosaicGuestConsoleController+HostedWebViewAutoresizing.inc",
        "host composition")
for token in ("setAutoresizingMask", "0x3Fu", "setAutoresizingMask"):
    require(guest_autoresize, token, "guest autoresizing")
require(host_autoresize, "UIViewAutoresizing", "native autoresizing")
require(host_autoresize, "0x3Fu", "autoresizing allowlist")

# Bootstrap AppKit behavior should be generic rather than reimplemented in the
# WebKit layer.
for token in ("- (void)addSubview:(NSView*)view", "- (CGFloat)backingScaleFactor"):
    require(appkit_core, token, "generic AppKit bootstrap")
for token in ("- (NSWindow*)window", "- (BOOL)makeFirstResponder:(id)responder"):
    require(appkit_window, token, "generic AppKit window bootstrap")

print("hosted system-WebKit desktop bootstrap contract: OK")
