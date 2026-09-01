#!/usr/bin/env python3
"""Guard the hosted-WebKit provider activation ordering used on real devices."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MODULE = ROOT / "apps/mobile-host/src/ui/guest/webkit/MosaicGuestConsoleController+HostedWebView.mm"
COMPOSITION = ROOT / "apps/mobile-host/src/ui/guest/webkit/MosaicGuestConsoleController+HostedWebView.inc"
CORE = ROOT / "apps/mobile-host/src/ui/guest/webkit/MosaicGuestConsoleController+HostedWebViewCore.inc"


def read(path: Path) -> str:
    if not path.is_file():
        raise AssertionError(f"missing hosted WebKit bootstrap source: {path.relative_to(ROOT)}")
    return path.read_text(encoding="utf-8")


module = read(MODULE)
composition = read(COMPOSITION)
core = read(CORE)

install = "MosaicHostedInstallAllProviders();"
deliver = "[controller mosaic_handleHostedWebViewRecord:record];"

if install not in module:
    raise AssertionError("the runner-line boundary must activate hosted WebKit providers")
if deliver not in module:
    raise AssertionError("hosted WebKit runner records are no longer delivered through the expected boundary")
if module.index(install) > module.index(deliver):
    raise AssertionError("provider activation must happen before the first WebKit record reaches the manager")

# Provider mutation is deliberately lazy with respect to process startup, but it
# must be complete synchronously once a real WebKit runner record reaches a live
# UIKit controller. Pre-main constructors were proven unsafe on device; a timer
# after manager creation was proven too late for initializer/configuration records.
if "__attribute__((constructor))" in composition:
    raise AssertionError("hosted WebKit providers must not return to pre-main constructor activation")
if "static void MosaicHostedInstallAllProviders(void)" not in composition:
    raise AssertionError("missing idempotent hosted WebKit provider installer")
if "dispatch_once" not in composition:
    raise AssertionError("provider installation must remain idempotent")

# The old delayed call may remain as a diagnostic fallback, but it can never be
# the only activation path again. This specifically protects the real-device
# ordering: WKWebView init -> AppKit window visible -> loadHTMLString.
if "10.0 * NSEC_PER_SEC" in core and install not in module:
    raise AssertionError("ten-second delayed activation cannot own the first WebKit record")

print("hosted system-WebKit provider bootstrap contract: OK")
