# Workstreams

The whitepaper defines parallel workstreams without reducing the overall project scope. Each workstream is independent at the CMake module level and can progress against its own milestones.

| ID | Workstream | Modules | Dependencies |
|---|---|---|---|
| WS-1 | Runtime foundations | `src/core`, `src/loader`, `src/vfs`, `src/process` | — |
| WS-2 | Compatibility layers | `src/objc`, `src/foundation`, `src/appkit`, `src/nib` | WS-1 |
| WS-3 | Desktop experience | `src/windowserver`*, `src/input`, `src/launchservices`, `src/xpc` | WS-2 |
| WS-4 | Graphics & media | `src/graphics`, `src/media`, `third_party` (Metal-first, ANGLE, optional MoltenVK) | WS-1 |
| WS-5 | Translation & execution backend | `src/dbt`, `src/exec`, `src/mosaicjit`, `third_party/StikJIT` | WS-1, ADR 0003 |
| WS-6 | Tooling & QA | `tools/api-diff`, `tools/shimgen`, `tools/difftest`, `db/`, `tests/*` | WS-2 |
| WS-7 | Swift overlay | `swift/MosaicKit` | WS-2 |

\* The Mosaic Window Server is currently the only module without a dedicated skeleton. Its internal architecture — compositor, surface tree, and scheduling model — will be defined by the ADR that formally approves it. See `docs/adr/`.

## Planned milestones

1. **M0 — Scaffold**: green build and smoke tests. *(completed)*
2. **M0.5 — Application preflight**: `.app` discovery, ARM64/ARM64e Mach-O parsing, initial routing, and testable console/AppKit fixtures. *(completed)*
3. **M1 — Loader**: real Mach-O mapping, chained fixups, and code-signature validation.
4. **M2 — Routing + forwarding**: complete framework router and end-to-end Darwin forwarding.
5. **M3 — Minimal AppKit** *(in progress)*: `NSWindow`, `NSView`, `NSTextField`, and `NSButton` are presented through UIKit by the first ARM64 iOS/iPadOS host; button target/action dispatch returns into the guest. Additional controls and event handling follow.
6. **M4 — Tooling loop complete**: automated api-diff → shimgen → compatdb pipeline.
