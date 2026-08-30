<div align="center">

<img src="assets/logo-nobg.png" width="560" alt="Mosaic" />

### A native-first macOS application compatibility runtime for iPhone and iPad.

Run ARM64 macOS application bundles and desktop-style workflows on iOS and iPadOS without booting a macOS virtual machine or shipping a macOS system image.

![Target: iOS / iPadOS](https://img.shields.io/badge/Target-iOS%20%2F%20iPadOS-2f6feb?style=flat-square)
![Guest: ARM64 / ARM64e](https://img.shields.io/badge/Guest-ARM64%20%2F%20ARM64e-8a63d2?style=flat-square)
![Execution: AOT](https://img.shields.io/badge/Execution-AOT-0ea5e9?style=flat-square)
![Minimum: iOS 17.4](https://img.shields.io/badge/Current%20AOT%20target-iOS%2017.4%2B-64748b?style=flat-square)
![Status: experimental](https://img.shields.io/badge/Status-experimental-f59e0b?style=flat-square)
![License: AGPL-3.0-only](https://img.shields.io/badge/License-AGPL--3.0--only-3da639?style=flat-square)

[Overview](#overview) · [Current state](#current-state) · [Architecture](#architecture) · [Security](#security-and-isolation) · [Build](#build) · [Documentation](#documentation)

</div>

---

## Overview

**Mosaic** is an experimental compatibility runtime for executing macOS software on iOS and iPadOS while preserving as much native Darwin execution as possible.

macOS and iOS already share a substantial foundation: **Darwin, Mach, ARM64, libSystem, Objective-C, Foundation, CoreGraphics, QuartzCore, Metal** and many lower-level system interfaces. Mosaic reuses that overlap instead of recreating a complete operating system.

> **Forward what already exists. Translate what differs. Reimplement only what is missing.**

Mosaic is not a full-system emulator and it does not redistribute macOS. Applications are imported into Mosaic, analyzed, prepared for the selected execution path and launched against a compatibility environment built from native framework forwarding, Mosaic-owned shims and targeted API translation.

> [!IMPORTANT]
> Mosaic has moved beyond fixture-only validation: real third-party application bundles now participate in the mobile AOT, compatibility, graphics and UI development loop. Broad macOS application compatibility is still **not** a project claim. Complex applications can reach deep into their startup path and still encounter an unsupported framework, selector, rendering behavior or process assumption.

## Current state

| Area | Current state |
|---|---|
| ARM64 / ARM64e Mach-O loading | **Functional** for the current supported loading path, including dependency resolution and fixups |
| Mobile AOT execution | **Functional** through signed, isolated runner extensions with file-backed preparation and caching |
| Framework routing and compatibility shims | **Functional and expanding**, with a centralized `ShimRegistry` and category-specific providers |
| Objective-C / Foundation compatibility | **Functional subset** used by both test fixtures and real application bring-up |
| AppKit → UIKit compatibility | **Functional subset** covering application, window, view, controls, menus, colors and additional Cocoa behavior |
| Qt / Cocoa / OpenGL compatibility | **Active compatibility frontier**; FreeCAD reaches Qt's Cocoa/OpenGL bootstrap, while a complete visible and usable FreeCAD UI remains active work |
| iPadOS desktop shell | **Functional and evolving**: desktop, Library window, Dock, wallpaper, minimization, fullscreen switching and Spaces |
| iPhone shell | **Functional and evolving**: Home, compact Dock, fullscreen stage, Mosaic navigation and visual app switching |
| Window Server / multi-app lifecycle | **In development**, with frontend-independent session, workspace, focus and z-order state |
| Per-guest sandbox | **Implemented on the mobile AOT path** using four independently sandboxed runner slots; strict isolation is enabled by default |
| Virtual CLI / Terminal | **Functional subset** with shell parsing, common POSIX commands and provider-backed installed executables |
| Runtime and toolchain sources | **Functional** with multiple HTTPS catalogs, dependency resolution, integrity checks, atomic activation and rollback |
| DMG application import | **Functional subset** with Mosaic's read-only UDIF, HFS+/HFSX and unencrypted APFS extraction path |
| Mosaic Drive / File Provider | **Integrated** as a separate VFS-facing extension, isolated from guest runner app groups |
| x86_64 dynamic binary translation | **Experimental / optional** and disabled by default |
| Device JIT path | **Archived experimental path**, isolated behind an explicit build option |
| Broad real-world application compatibility | **Not yet guaranteed** |

The distinction between *loadable* and *behaviorally compatible* is deliberate. Mosaic tracks native forwarding, native augmentation, Mosaic-owned implementations and compatibility fallbacks separately so a successful loader pass is not presented as proof that an application is fully supported.

## Architecture

Mosaic is an **application compatibility layer**, not a macOS virtual machine.

```text
.app / .dmg
    │
    ▼
Import · VFS · application library
    │
    ▼
Preflight · Mach-O closure audit · launch planning
    │
    ▼
AOT preparation + isolated runner-slot lease
    │
    ▼
Mach-O loader · dependency resolution · fixups
    │
    ▼
Framework router / ShimRegistry
    ├──► native Darwin / iOS forwarding
    ├──► native augmentation
    ├──► Mosaic compatibility providers
    └──► explicit fallback / unsupported surfaces
    │
    ▼
Foundation · AppKit · graphics · media · system translation
    │
    ▼
UIKit · CoreGraphics · IOSurface · QuartzCore · Metal
    │
    ▼
iPad desktop shell / iPhone fullscreen shell
```

Process-oriented guest behavior has a parallel path:

```text
system() / popen() / shell / Terminal
    │
    ▼
Mosaic process layer
    ├──► virtual shell + POSIX builtins
    ├──► installed runtime/tool providers
    └──► explicit network / execution policy
```

The terminal is therefore a consumer of the same process subsystem exposed to guest applications; it is not a separate shell implementation hidden in the UI.

## Native-first compatibility

Mosaic avoids application-specific patches whenever a missing behavior can be implemented generically.

The compatibility workflow is built around the complete guest import closure:

1. inspect every Mach-O image and imported dependency;
2. compare required symbols and Objective-C surfaces with the iOS SDK and installed Mosaic providers;
3. generate only ABI-safe identity/data shims automatically;
4. implement typed functions, selectors and stateful Cocoa behavior in the appropriate compatibility module;
5. validate the result against native macOS behavior where practical.

For example, the current Qt/OpenGL work used by FreeCAD implements the Cocoa contracts Qt expects around `NSOpenGLContext`, `NSOpenGLPixelFormat`, `NSColor`, view/drawable state and related selectors. The goal is reusable Qt/Cocoa compatibility, not a FreeCAD-specific bypass.

A guest closure can be audited directly:

```bash
python3 scripts/audit_guest_compatibility.py \
  /Applications/FreeCAD.app \
  --shim-root ios/MosaicAOT/.build/sym/Debug-iphoneos \
  --summary --strict
```

During a device build, `MOSAIC_GUEST_APP` also feeds the audit/shim-generation path automatically.

## Security and isolation

Native guest code cannot be treated as trusted simply because it runs through a compatibility layer. Mosaic therefore uses **iOS process/container isolation as the primary security boundary** for the mobile AOT path.

The release runner package contains four equivalent AOT extension slots. Each slot has its own bundle identity and app-group/container identity. One active guest owns one slot, and two active untrusted guests are never intentionally placed in the same runner process or writable guest container.

A slot is generation-bound and must be sanitized before reuse. Ambiguous termination does not authorize cleanup or immediate reuse; Mosaic prefers temporarily losing capacity over risking a stale process sharing a sandbox identity with a new guest.

This design keeps normal guest file I/O on the kernel fast path: isolation is established at launch instead of adding expensive policy IPC or path canonicalization to every read and write. `SandboxPolicy`, VFS restrictions and compatibility interposition remain defense in depth rather than being described as the primary boundary.

See **[ADR 0009 — isolated runner-slot sandbox](docs/adr/0009-isolated-runner-slot-sandbox.md)** for the complete lifecycle and packaging contract.

## Terminal, runtimes and toolchains

iOS does not provide desktop-style unrestricted child-process creation, so Mosaic implements a bounded process compatibility layer rather than silently forwarding guest commands into the host environment.

The virtual CLI currently covers shell entry points such as `sh`, `bash` and `zsh -c`, shell composition, environment handling and a useful POSIX command subset including filesystem, text and system-information tools. Unsupported commands fail explicitly instead of escaping into arbitrary host executables.

Mosaic also has a runtime/toolchain package system. Sources can publish packages in categories such as:

- runtimes;
- compilers;
- toolchains;
- package managers;
- utilities;
- SDKs.

The built-in bootstrap set currently requires **curl, POSIX tools and the POSIX shell**. The repository also contains build/package paths for additional runtimes and tools such as Python, Node.js, Bun and archive utilities.

Package installation supports dependency graphs, source priority, package/source provenance, SHA-256 and exact-size verification, atomic activation, rollback state and periodic update checks. Third-party sources are still executable-code trust decisions; integrity checks do not make an untrusted publisher safe.

See **[Runtime & Toolchain Sources](docs/TOOLCHAIN_SOURCES.md)** and **[ADR 0009 — virtual CLI runtime](docs/adr/0009-virtual-cli-runtime.md)**.

## Mobile experience

Mosaic shares one runtime, VFS, launch planner and security model across iPad and iPhone, but it does not force one presentation model onto both devices.

### iPadOS

The iPad host is desktop-oriented. It presents Mosaic's application library and guest sessions through a desktop shell with a configurable Dock, persistent wallpaper, window presentation, minimization/fullscreen semantics and Spaces. Runtime session/window state remains separate from UIKit so the shell is a presenter rather than the source of execution truth.

### iPhone

The iPhone host uses a compact fullscreen model with its own Home surface, system Dock, fullscreen stage and visual app switcher. It reuses the same application identities, VFS and guest execution policy without importing desktop-window assumptions into the phone UI.

### Files

Mosaic's curated VFS is also exposed through **Mosaic Drive**, a separate File Provider extension. The File Provider has access to the VFS app group only; it does not receive the private app groups used by AOT guest slots.

## Application import

Mosaic can import ordinary `.app` bundles and contains its own read-only Apple disk-image/filesystem extraction path for application bundles distributed inside DMGs.

The current unpacker handles UDIF images and extracts supported HFS+/HFSX and unencrypted APFS filesystems without requiring a macOS mount operation on iOS. Parser boundaries use explicit bounds/overflow checks because disk images are treated as untrusted input.

Mosaic does not ship Apple system files or third-party applications. Users and developers are responsible for supplying software they are authorized to use.

## Build

Mosaic currently targets developers and contributors rather than general end users.

### Requirements

- macOS
- Xcode and the iOS SDK for device builds
- XcodeGen for the AOT runner and File Provider projects
- CMake **3.28+**
- Ninja
- Python **3.11+**
- an Apple development/signing setup for the mobile host and extensions

The current AOT runner project targets **iOS/iPadOS 17.4+**.

### Host validation

```bash
cmake -B build -G Ninja \
  -DMOSAIC_BUILD_TESTS=ON \
  -DMOSAIC_BUILD_DBT=OFF

cmake --build build
ctest --test-dir build --output-on-failure
```

This is the fastest path for loader, compatibility, VFS, process, tooling and fixture validation.

### iOS / iPadOS host

```bash
scripts/build_mobile_host.sh "<device-UDID>"
```

The packaging script builds the mobile host, four AOT runner extensions and the Mosaic Drive File Provider, then signs the complete product according to the configured development identity/provisioning setup.

To include a real guest compatibility audit during the build:

```bash
MOSAIC_GUEST_APP="/Applications/FreeCAD.app" \
  scripts/build_mobile_host.sh "<device-UDID>"
```

## Repository map

| Path | Purpose |
|---|---|
| `src/` | Core runtime, loader, routing, VFS, process model, compatibility, graphics, media, AOT and Window Server modules |
| `apps/mobile-host/` | iPad/iPhone shells, application library, Terminal, Files, Settings, Store/source UI and launch coordination |
| `ios/MosaicAOT/` | Signed AOT runner extensions and mobile compatibility frameworks |
| `ios/MosaicFileProvider/` | Mosaic Drive File Provider extension |
| `swift/MosaicKit/` | Swift runtime overlay |
| `tools/` | Host runner, AOT tooling, API diffing, shim generation, differential testing and diagnostics |
| `scripts/` | Build, packaging, compatibility-audit and runtime publishing helpers |
| `examples/` | Small macOS applications used for end-to-end validation |
| `tests/` | Unit, architecture, compatibility and integration coverage |
| `db/` | Compatibility profiles, schemas and generated compatibility data |
| `docs/` | Architecture decisions, workstreams, security design and project documentation |
| `third_party/` | Pinned external dependencies and their original licensing material |

## Development direction

The highest-value work is currently concentrated on:

- expanding generic AppKit/Cocoa compatibility for complex real applications;
- completing the Qt/OpenGL path through fully rendered and interactive application UIs;
- tightening Window Server and multi-application lifecycle integration;
- broadening process semantics beyond the current virtual CLI subset;
- making runtime/toolchain and compatibility coverage easier to distribute without rebuilding the entire host;
- reducing launch cost and compatibility overhead on hot paths;
- keeping x86_64 translation and JIT research isolated from the native ARM64-first architecture.

Mosaic should become broader by improving reusable platform contracts, not by accumulating per-application hacks.

## Documentation

- **[Workstreams and milestones](docs/WORKSTREAMS.md)** — major runtime workstreams and historical milestones.
- **[Runtime & Toolchain Sources](docs/TOOLCHAIN_SOURCES.md)** — catalog format, dependencies, trust model and updates.
- **[Isolated runner-slot sandbox](docs/adr/0009-isolated-runner-slot-sandbox.md)** — per-guest mobile security boundary.
- **[Virtual CLI runtime](docs/adr/0009-virtual-cli-runtime.md)** — shell/process compatibility model.
- **[Desktop shell, Dock and wallpaper](docs/adr/0011-desktop-shell-dock-and-wallpaper.md)** — iPad desktop presentation architecture.
- **[Dedicated iPhone shell](docs/adr/0014-phone-mobile-shell.md)** — compact mobile presentation architecture.
- **[Compatibility shims](src/compatibility/shims/README.md)** — guest closure audit and shim-generation workflow.
- **[Licensing and provenance](docs/LICENSING.md)** — third-party origin and license tracking.

## Development philosophy

Mosaic favors compatibility work that is measurable, generic and testable. New behavior should be compared with native macOS where practical, kept behind explicit subsystem boundaries and implemented without replacing host functionality that can already be reused safely.

Compatibility fallbacks are not treated as finished implementations, and application-specific hacks should not become architecture.

## Acknowledgements

The multi-application/window-management direction is conceptually inspired in part by **[Nyxian](https://github.com/emexlab/Nyxian)** by **emexlab**. This credit applies specifically to the window/session-management idea. Mosaic's implementation is an independent clean-room design built around its own runtime and Window Server; no Nyxian source code is incorporated.

## License

Mosaic-owned source code is licensed under the **GNU Affero General Public License v3.0 only** (`AGPL-3.0-only`). Third-party components retain their original licenses and provenance; see [`docs/LICENSING.md`](docs/LICENSING.md) and the material under `third_party/`.
