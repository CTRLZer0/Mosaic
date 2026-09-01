#!/usr/bin/env python3
"""Generation-lease guardrails for the composed Hosted System WebKit guest facade."""

from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
APPKIT = ROOT / "src/compatibility/shims/ios/appkit"


def read(path: Path) -> str:
    if not path.is_file():
        raise AssertionError(f"missing lease-contract input: {path.relative_to(ROOT)}")
    return path.read_text(encoding="utf-8")


def require(text: str, token: str, label: str) -> None:
    if token not in text:
        raise AssertionError(f"{label}: missing {token!r}")


def forbid(text: str, token: str, label: str) -> None:
    if token in text:
        raise AssertionError(f"{label}: forbidden {token!r}")


composition = read(APPKIT / "MosaicHostedWebKit.inc")
input_transport = read(APPKIT / "MosaicAppKitInput.m")

# The feature adapters are intentionally macro-renamed. The final frame-snapshot
# adapter must therefore be followed by one ordinary, non-prefixed entry point;
# otherwise MosaicAppKitInput has no stable symbol and new adapters can bypass
# the generation gate by accident.
frame_include = '#include "MosaicHostedWebKitFrameSnapshots.inc"'
final_signature = "static BOOL MosaicHostedWebViewHandleControlPayload(NSDictionary* payload)"
require(composition, frame_include, "composed frame adapter")
require(composition, final_signature, "public composed callback entrypoint")
if composition.index(final_signature) < composition.index(frame_include):
    raise AssertionError("public callback entrypoint must wrap the complete adapter chain")
require(composition, "MosaicHostedWebViewHandleControlPayloadFrameSnapshots(payload)",
        "final adapter dispatch")

# A callback is valid only when both the current runner lease and the supplied
# lease exist and match exactly. Missing inputKey must never mean "current".
for token in (
    "MosaicHostedWebViewPayloadMatchesCurrentLease",
    "expectedKey.length > 0 && suppliedKey.length > 0",
    "[suppliedKey isEqualToString:expectedKey]",
    'if (![kind hasPrefix:@"webView"])',
    "if (!MosaicHostedWebViewPayloadMatchesCurrentLease(payload)) return YES;",
):
    require(composition, token, "strict generation gate")

# Invalid WebKit records are consumed rather than falling through to NSEvent.
# Only the one composed symbol may cross the AppKit input boundary.
require(input_transport, "MosaicHostedWebViewHandleControlPayload(payload)",
        "AppKit WebKit control entrypoint")
forbid(input_transport, "MosaicHostedWebViewHandleControlPayloadCore(",
       "direct core bypass")
forbid(input_transport, "MosaicHostedWebViewHandleControlPayloadFrameSnapshots(",
       "direct adapter bypass")
forbid(input_transport, "MosaicHostedWebViewHandleControlPayloadEdgeCases(",
       "direct edge adapter bypass")
forbid(input_transport, "MosaicHostedWebViewHandleControlPayloadCookies(",
       "direct cookie adapter bypass")

# The core itself is also strict, providing defense in depth after the composed
# boundary. New feature layers may add narrower checks but cannot weaken this.
core = read(APPKIT / "MosaicHostedWebKitCore.inc")
for token in (
    "expectedKey.length == 0 || suppliedKey.length == 0",
    "![suppliedKey isEqualToString:expectedKey]",
):
    require(core, token, "core lease defense")

# No feature adapter may resurrect the old permissive convention where a
# missing inputKey silently became the current generation. Adapters that need a
# local defense use the same central predicate as the public entrypoint.
for path in sorted(APPKIT.glob("MosaicHostedWebKit*.inc")):
    text = read(path)
    forbid(text, ": expectedKey;", f"permissive lease fallback in {path.name}")

edge_cases = read(APPKIT / "MosaicHostedWebKitEdgeCases.inc")
cookies = read(APPKIT / "MosaicHostedWebKitCookies.inc")
require(edge_cases, "MosaicHostedWebViewPayloadMatchesCurrentLease(payload)",
        "edge callback defense")
require(cookies, "MosaicHostedWebViewPayloadMatchesCurrentLease(payload)",
        "cookie/data-store callback defense")

print("hosted system-WebKit generation lease contract: OK")
