<div align="center">

<img src="assets/logo-nobg.png" width="560" alt="Mosaic" />

### A native-first macOS application compatibility runtime for iOS and iPadOS.

![Target: iOS / iPadOS](https://img.shields.io/badge/Target-iOS%20%2F%20iPadOS-2f6feb?style=flat-square)
![Guest: ARM64 / ARM64e](https://img.shields.io/badge/Guest-ARM64%20%2F%20ARM64e-8a63d2?style=flat-square)
![Runtime: Darwin](https://img.shields.io/badge/Runtime-Darwin-0ea5e9?style=flat-square)
![Status: experimental](https://img.shields.io/badge/Status-experimental-f59e0b?style=flat-square)

[Overview](#overview) · [Architecture](#architecture) · [Project status](#project-status) · [Build](#build) · [Documentation](#documentation)

</div>

---

## Overview

**Mosaic** is an experimental compatibility runtime for running macOS applications on
iOS and iPadOS without booting a macOS virtual machine or shipping a macOS system image.

macOS and iOS already share a large part of the same foundation: **Darwin, Mach, ARM64,
libSystem, Objective-C, Foundation, CoreGraphics, QuartzCore, and Metal**. Mosaic takes
advantage of that overlap instead of recreating an entire operating system.

> **Forward what already exists, translate what differs, and reimplement only what is missing.**

The result is a native-first architecture: macOS application bundles are loaded directly,
compatible host functionality is reused, and the gaps between macOS and iOS are handled by
routing, compatibility overlays, and targeted API translation.

> [!IMPORTANT]
> Mosaic is under active development. The repository currently validates core runtime,
> loader, execution, and UI-translation paths with controlled applications and test
> fixtures. Broad third-party macOS application compatibility is **not** expected yet.

## Architecture

Mosaic is an **application compatibility layer**, not a full-system emulator.

```text
macOS .app
    │
    ▼
Mach-O loader
    │
    ▼
Framework routing
    ├──► native Darwin / iOS frameworks
    ├──► compatibility overlays
    └──► reimplemented missing APIs
    │
    ▼
AppKit and runtime translation
    │
    ▼
UIKit · CoreGraphics · QuartzCore · Metal
    │
    ▼
iOS / iPadOS
```

Launches follow a generic planning path: the application is analyzed, a
declarative compatibility profile is resolved, and the execution planner picks
the appropriate registered execution path. Profiles live under `db/compat/` and
are not hard-coded into `src/`.

Runtime services expose a persistent run-session store and a frontend-independent
Window Server model. Application sessions and workspaces keep lifecycle, focus,
z-order and input ownership outside UIKit presenters. The iPadOS host builds a
desktop shell on top of that model with persistent per-app containers, Home Screen
launch shortcuts, a configurable edge dock, minimization semantics and custom
wallpaper presentation.

At a high level, Mosaic:

- loads **ARM64 / ARM64e Mach-O** applications and their private dependencies;
- handles the runtime work normally performed around dyld loading and fixups;
- forwards compatible Apple framework behavior to the host whenever possible;
- provides Objective-C, Foundation, and AppKit compatibility layers where APIs differ;
- translates supported AppKit UI concepts into native UIKit objects on iOS/iPadOS;
- separates guest lifecycle/window state from the mobile desktop presenter;
- supports file-backed AOT execution while optional translation research remains isolated.

Mosaic does **not** attempt to package or reproduce macOS itself. The goal is to preserve
as much native execution as possible while adapting the application-facing environment.

## Project status

| Area | Status |
|---|---|
| ARM64 / ARM64e Mach-O loading | **Implemented** for the current validation path |
| dyld-style dependency resolution and fixups | **Implemented** for supported fixture coverage |
| Objective-C runtime integration | **Functional subset** |
| Foundation compatibility | **Functional subset** |
| AppKit → UIKit translation | **Early functional subset**, with application/window/view/text/button paths plus typed common controls and menu state |
| iOS / iPadOS desktop shell | **In development**, with dock/wallpaper/library-window presentation |
| Multi-application lifecycle/workspaces | **In development**, state model and contracts implemented |
| File-backed AOT execution | **Implemented**, still evolving |
| Device JIT integration | **Experimental / isolated** |
| x86_64 dynamic binary translation | **Experimental / optional** |
| Broad real-world application compatibility | **Not yet a project claim** |

Status above describes what is implemented and exercised by the repository today; it is
not a compatibility guarantee for arbitrary macOS software. Compatibility shims distinguish
native forwarding, native augmentation, Mosaic-owned reimplementation, and explicit fallback
surfaces so loader coverage is not presented as behavioral compatibility.

## Build

Mosaic currently targets developers and contributors rather than end users.

### Requirements

- macOS with Xcode command-line tools
- CMake **3.28+**
- Ninja
- Python **3.11+**

### Host validation

```bash
cmake -B build -G Ninja -DMOSAIC_BUILD_TESTS=ON -DMOSAIC_BUILD_DBT=OFF
cmake --build build
ctest --test-dir build --output-on-failure
```

The host build is the fastest way to exercise the loader, compatibility layers, tooling,
and end-to-end application fixtures.

### iOS / iPadOS host

For a signed device build:

```bash
scripts/build_mobile_host.sh "<device-UDID>"
```

The mobile host combines the application library, desktop presenter and runtime into the
user-facing `MosaicMobile.app` container.

## Repository

| Path | Purpose |
|---|---|
| `src/` | Runtime, loader, routing, compatibility layers, execution, graphics, and media |
| `apps/`, `ios/` | iOS/iPadOS host application and platform integration |
| `swift/MosaicKit/` | Swift runtime overlay |
| `tools/` | API diffing, shim generation, differential testing, and host utilities |
| `examples/` | Small macOS applications used for end-to-end validation |
| `tests/` | Unit and differential test coverage |
| `db/` | Compatibility database and schemas |
| `docs/` | Architecture decisions, workstreams, milestones, and provenance |
| `third_party/` | Pinned external dependencies and their licensing material |

The README intentionally stays high-level. Detailed implementation notes belong in the
project documentation and ADRs rather than on the front page.

## Documentation

- **[Workstreams and milestones](docs/WORKSTREAMS.md)** — component ownership, dependencies,
  and development milestones.
- **[Architecture Decision Records](docs/adr/)** — architectural choices and their rationale.
- **[Desktop shell, dock and wallpaper](docs/adr/0011-desktop-shell-dock-and-wallpaper.md)** —
  presentation/lifecycle boundary and desktop interaction model.
- **[Licensing and provenance](docs/LICENSING.md)** — dependency origin, integration model,
  and licensing status.
- **[Dual licensing](docs/DUAL_LICENSING.md)** — Community, Commercial and Private Preview
  distribution model.

## Development philosophy

Mosaic favors compatibility work that can be measured and tested. New behavior should be
validated against native macOS where practical, isolated behind clear subsystem boundaries,
and introduced without silently replacing host functionality that can already be reused.

The project is intentionally **native-first**: emulation and translation are tools for the
parts that require them, not the default answer for the entire stack.

## Acknowledgements

The multi-application/window-management direction is conceptually inspired in part by
**[Nyxian](https://github.com/emexlab/Nyxian)** by **emexlab**. This credit applies specifically
to the window/session-management idea. Mosaic's implementation is an independent clean-room
design built around its own runtime and Window Server; no Nyxian source code is incorporated.

## Licensing

Mosaic uses a dual-licensing model for code whose copyright holders have granted the
necessary rights:

- **Community releases:** Mosaic-owned source is available under **GNU Affero General Public
  License v3.0 only (`AGPL-3.0-only`)**.
- **Commercial:** authorized licensors may grant separate commercial/enterprise rights under
  [`LICENSE-COMMERCIAL.md`](LICENSE-COMMERCIAL.md) and an applicable Order Form.
- **Private Preview:** non-public prerelease/testing builds may be supplied under
  [`LICENSE-PRIVATE-PREVIEW.md`](LICENSE-PRIVATE-PREVIEW.md).

Third-party components retain their original licenses in every distribution channel. See
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md), [`docs/LICENSING.md`](docs/LICENSING.md),
and the material under `third_party/licenses/`.

See [`docs/DUAL_LICENSING.md`](docs/DUAL_LICENSING.md) for the complete project policy.