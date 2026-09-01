# Workstreams

The whitepaper defines parallel workstreams without reducing the overall project scope. Each workstream is independent at the CMake module level and can progress against its own milestones.

| ID | Workstream | Modules | Dependencies |
|---|---|---|---|
| WS-1 | Runtime foundations | `src/core`, `src/loader`, `src/vfs`, `src/process` | — |
| WS-2 | Compatibility layers | `src/objc`, `src/foundation`, `src/appkit`, `src/nib`, `src/compatibility` | WS-1 |
| WS-3 | Desktop experience | `src/windowserver`, `src/input`, `src/launchservices`, `src/xpc` | WS-2 |
| WS-4 | Graphics & media | `src/graphics`, `src/media`, `third_party` (Metal-first, ANGLE, optional MoltenVK) | WS-1 |
| WS-5 | Translation & execution backend | `src/dbt`, `src/exec`, `src/mosaicjit`, `third_party/StikJIT` | WS-1, ADR 0003 |
| WS-6 | Tooling & QA | `tools/api-diff`, `tools/shimgen`, `tools/difftest`, `db/`, `tests/*` | WS-2 |
| WS-7 | Swift overlay | `swift/MosaicKit` | WS-2 |

`src/windowserver` now has a dedicated module and participates in architecture tests. Its current surface is still intentionally early: compositor/surface scheduling, multi-window ownership, external-display behavior, and broader guest integration remain active WS-3 work rather than being hidden in UIKit presenters.

## Planned milestones

1. **M0 — Scaffold**: green build and smoke tests. *(completed)*
2. **M0.5 — Application preflight**: `.app` discovery, ARM64/ARM64e Mach-O parsing, initial routing, and testable console/AppKit fixtures. *(completed)*
3. **M1 — Loader**: real Mach-O mapping, chained fixups, and code-signature validation. *(implemented for current validation coverage; hardening continues)*
4. **M2 — Routing + forwarding**: complete framework router and end-to-end Darwin forwarding. *(in progress; compatibility routing is being centralized in `src/compatibility`)*
5. **M3 — Minimal AppKit** *(in progress)*: `NSWindow`, `NSView`, `NSTextField`, and `NSButton` are presented through UIKit by the first ARM64 iOS/iPadOS host; button target/action dispatch returns into the guest. Common controls and menus now expose typed stateful compatibility surfaces; remaining identity-only classes must be promoted according to observed guest use.
6. **M4 — Tooling loop complete**: automated api-diff → shimgen → compatdb pipeline.
