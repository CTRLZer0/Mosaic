<div align="center">

<img src="assets/logo-nobg.png" width="560" alt="Mosaic" />

### A native-first, cross-platform application runtime.

**Run software across operating systems — natively where possible, translated only where necessary.**

![Status: active development](https://img.shields.io/badge/status-active%20development-22c55e?style=flat-square)
![License: AGPL-3.0](https://img.shields.io/badge/community-AGPL--3.0-663399?style=flat-square)
![Host: iPadOS](https://img.shields.io/badge/host-iPadOS-8b949e?style=flat-square)
![Host: Windows](https://img.shields.io/badge/host-Windows-0078D4?style=flat-square)
![Runtime: native first](https://img.shields.io/badge/runtime-native--first-0ea5e9?style=flat-square)

[Overview](#overview) · [Platforms](#platforms) · [What works today](#what-works-today) · [Architecture](#architecture) · [Build](#build) · [Contributing](#contributing)

</div>

---

## Overview

**Mosaic** is an experimental application runtime and compatibility platform designed to run software from different operating-system ecosystems on different hosts.

It began as a way to execute macOS applications directly on iPadOS. That work has grown into a more general architecture: loaders, runtime services, compatibility providers, graphics backends, a virtual filesystem, process and window management, CLI support, sandboxing, and execution backends are being separated from any single guest or host platform.

> **Forward what already exists. Translate what differs. Reimplement only what is missing.**
Mosaic is **not** a remote-desktop or cloud-streaming project, and it does not require booting a complete guest operating system just to launch an application. The preferred path is direct execution of compatible guest code, with ABI/API adaptation around it. Dynamic translation is reserved for cases where the guest architecture genuinely differs from the host.

The long-term goal is an **N×N execution model**: guest personalities such as macOS, Windows, Linux, Android, and CLI environments sharing one Mosaic core, while host backends provide the platform-specific integration for iPadOS, Windows, Android, Linux, macOS, and future systems.

> [!IMPORTANT]
> Mosaic is under rapid development. A platform appearing in the roadmap does **not** mean arbitrary applications for that platform already work. The tables below distinguish working paths from active development and planned support.

## Platforms

<p align="center">
  <img src="https://cdn.simpleicons.org/apple/A2AAAD" alt="Apple" width="52" height="52" />&nbsp;&nbsp;&nbsp;&nbsp;
  <img src="https://cdn.jsdelivr.net/gh/devicons/devicon@latest/icons/windows11/windows11-original.svg" alt="Windows" width="52" height="52" />&nbsp;&nbsp;&nbsp;&nbsp;
  <img src="https://cdn.jsdelivr.net/gh/devicons/devicon@latest/icons/linux/linux-original.svg" alt="Linux" width="52" height="52" />&nbsp;&nbsp;&nbsp;&nbsp;
  <img src="https://cdn.jsdelivr.net/gh/devicons/devicon@latest/icons/android/android-original.svg" alt="Android" width="52" height="52" />
</p>

### Host platforms

| Platform | Status | Current role |
|---|---|---|
| <img src="https://cdn.simpleicons.org/apple/A2AAAD" width="20" alt="Apple" /> **iPadOS / iOS** | **Working / primary** | Main mobile host; macOS application and CLI execution, desktop shell, VFS, graphics and runtime integration |
| <img src="https://cdn.jsdelivr.net/gh/devicons/devicon@latest/icons/windows11/windows11-original.svg" width="20" alt="Windows" /> **Windows** | **Active development** | Native host backend for Darwin/macOS compatibility, graphics providers, runtime validation and Xcode bring-up |
| <img src="https://cdn.simpleicons.org/apple/A2AAAD" width="20" alt="Apple" /> **macOS** | **Development / validation** | Native reference host, tooling, ABI comparison, dependency analysis and build workflows |
| <img src="https://cdn.jsdelivr.net/gh/devicons/devicon@latest/icons/android/android-original.svg" width="20" alt="Android" /> **Android** | **Roadmap** | Planned host backend built on the same Mosaic core rather than a separate compatibility stack |
| <img src="https://cdn.jsdelivr.net/gh/devicons/devicon@latest/icons/linux/linux-original.svg" width="20" alt="Linux" /> **Linux** | **Roadmap** | Planned desktop/server host backend |

### Guest ecosystems

| Guest / workload | Status | Notes |
|---|---|---|
| <img src="https://cdn.simpleicons.org/macos/A2AAAD" width="20" alt="macOS" /> **macOS applications** | **Working / expanding** | ARM64/ARM64e Mach-O loading, Objective-C runtime integration, framework providers, AppKit compatibility and real application bring-up |
| **CLI / Unix-style workloads** | **Working** | Terminal environment, VFS-backed execution, networking/tooling integration and packaged CLI runtimes |
| <img src="https://cdn.jsdelivr.net/gh/devicons/devicon@latest/icons/windows11/windows11-original.svg" width="20" alt="Windows" /> **Windows applications** | **Roadmap** | Planned Windows guest personality sharing Mosaic execution, graphics, filesystem and windowing infrastructure |
| <img src="https://cdn.jsdelivr.net/gh/devicons/devicon@latest/icons/linux/linux-original.svg" width="20" alt="Linux" /> **Linux applications** | **Roadmap** | Planned ELF/Linux personality with reuse of the common POSIX and VFS substrate |
| <img src="https://cdn.jsdelivr.net/gh/devicons/devicon@latest/icons/android/android-original.svg" width="20" alt="Android" /> **Android applications** | **Roadmap** | Planned Android guest personality sharing the common Linux/ELF-facing foundation where practical |

## What works today

Mosaic already exercises several very different application stacks rather than a single hand-tuned demo path:

- **FreeCAD runs on iPadOS through Mosaic**, validating a substantial Qt, desktop-GUI and OpenGL-oriented workload.
- **RPCS3 reaches its JIT requirement on iPadOS**; the remaining blocker is JIT availability rather than basic application loading.
- **CLI applications are supported**, including terminal-hosted workloads using Mosaic's runtime environment and VFS.
- **Xcode compatibility is in active bring-up on both iPadOS and Windows**, driving broader AppKit, Objective-C/Swift runtime and framework coverage.
- The Windows backend now participates directly in Darwin/macOS compatibility work instead of existing only as a tooling host.

These milestones are compatibility evidence, not a promise that every application in the same category will already run unmodified.
## Architecture

Mosaic is being structured around a deliberate separation between **guest personalities**, a **platform-neutral core**, and **host backends**. The aim is to avoid building a different project for every guest/host pair.

```text
Guest personalities
macOS · CLI · Windows* · Linux* · Android*
              │
              ▼
┌───────────────────────────────────────────────┐
│                  Mosaic Core                  │
│ loaders · ABI/runtime · VFS · process · IPC  │
│ graphics · WindowServer · input · networking │
│ sandbox · packaging · execution backends     │
└───────────────────────────────────────────────┘
              │
              ▼
Host backends
iPadOS · Windows · macOS/dev · Android* · Linux*
```

`*` Roadmap / not yet a general compatibility claim.

For the macOS personality, applications pass through a dependency-aware loading and compatibility pipeline rather than a crash-by-crash shim loop. The **Dependency Engine** analyzes the guest closure, resolves providers, follows re-exports and separates native forwarding, native augmentation, Mosaic-owned implementations and explicit fallbacks.

The Objective-C path uses the CTRLZer0 `libobjc2` runtime work, while graphics are routed through host-aware providers and facades instead of being hard-coded to one operating system.
### Core capabilities

| Area | Status |
|---|---|
| ARM64 / ARM64e Mach-O loading | **Working**, hardening continues |
| Dependency closure analysis and provider routing | **Working / actively expanding** |
| dyld-style dependency resolution and fixups | **Working for current application coverage** |
| Objective-C runtime integration | **Working / expanding** |
| Foundation and Apple framework compatibility | **Working subsets / expanding** |
| AppKit compatibility | **Working subset / rapidly expanding** |
| Qt / QPA integration | **Working path**, used by real workloads |
| OpenGL / graphics provider architecture | **Working / expanding across hosts** |
| VFS and application containers | **Working / expanding** |
| CLI and terminal environment | **Working** |
| WindowServer / multi-window model | **Active development** |
| Sandbox and per-application isolation | **Active development** |
| File-backed AOT execution | **Working / evolving** |
| JIT integration | **Experimental / platform-constrained** |
| x86_64 dynamic translation | **Experimental / optional** |

## Development model

Compatibility work is designed to be **systematic and reusable**. New application support should improve a provider, runtime service, ABI bridge, graphics backend, loader path, or other shared subsystem instead of introducing guest-specific patches whenever possible.

The normal compatibility loop is:

1. inspect the complete guest dependency closure;
2. resolve imports against the current Mosaic provider registry;
3. generate ABI-safe exports where possible;
4. implement typed behavior only where semantics require it;
5. validate with deterministic host tests;
6. confirm the result on the real target platform.
## Build

Mosaic currently targets developers and contributors rather than end users. CMake is the common entry point for host-side builds and tests.

### Common requirements

- CMake **3.28+**
- a modern C/C++ toolchain
- Python **3.11+**
- platform SDK/tooling for the host being built

### Host validation

```bash
cmake -S . -B build -DMOSAIC_BUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Multi-config generators such as Visual Studio may additionally require `--config RelWithDebInfo` and `ctest -C RelWithDebInfo`.

### FastCi compiler cache

Host builds can use [FastCi](https://github.com/seregonwar/FastCi) as a
drop-in compiler cache. CMake picks it up automatically when `fastci` is on
`PATH`, or it can be selected explicitly:

```bash
cmake -S . -B build -G Ninja \
  -DMOSAIC_USE_FASTCI=ON \
  -DMOSAIC_FASTCI_EXECUTABLE=/path/to/fastci
```

FastCi is optional and never changes targets or source files. See
[docs/fastci.md](docs/fastci.md) for cache, Remote CAS, CI and MSVC limits.

### iOS / iPadOS host

A signed device build can be produced from macOS with:

```bash
scripts/build_mobile_host.sh "<device-UDID>"
```

The mobile host combines the application library, desktop/window presentation, terminal environment, runtime services and compatibility infrastructure into the user-facing Mosaic container.

## Repository

| Path | Purpose |
|---|---|
| `src/` | Core runtime, loaders, execution, compatibility, graphics, VFS, WindowServer and platform-neutral infrastructure |
| `apps/` | User-facing hosts, mobile desktop, library, terminal, settings, packaging and platform UI |
| `ios/` | iOS/iPadOS runners, AOT integration and device-side components |
| `macos/` | macOS development, compatibility and laboratory tooling |
| `tools/` | Compatibility analysis, shim generation, QPA support, differential testing and utilities |
| `scripts/` | Build, packaging, auditing, runtime publication and device workflows |
| `tests/` | Unit, contract, regression and end-to-end coverage |
| `db/` | Compatibility metadata and schemas |
| `locales/` | Bundled localization data |
| `docs/` | Architecture decisions, workstreams, testing strategy, licensing and design notes |
| `third_party/` | Pinned external runtimes, translation/graphics components and licensing material |

## Documentation

- **[Development guide](AGENTS.md)** — required workflow for compatibility, providers, Dependency Engine usage and regression policy.
- **[Workstreams and milestones](docs/WORKSTREAMS.md)** — subsystem ownership and milestone tracking.
- **[Architecture Decision Records](docs/adr/)** — architectural choices and rationale.
- **[Testing strategy](docs/testing-strategy.md)** — test layers, labels and regression expectations.
- **[Licensing and provenance](docs/LICENSING.md)** — dependency origin, integration model and licensing status.
- **[Dual licensing](docs/DUAL_LICENSING.md)** — Community, Commercial and Private Preview distribution model.

## Development philosophy

Mosaic favors compatibility work that can be measured, generalized and tested. Native host functionality is reused whenever its ABI and behavior are suitable; compatibility code exists for the delta rather than replacing an entire platform API without reason.

The project is intentionally **native-first**. Emulation, DBT, JIT and AOT are execution tools for the cases that require them, not the default answer for every workload.
## Contributing

Mosaic welcomes technically rigorous contributions across runtime, loader, compatibility, graphics, tooling, UI, testing and platform backends.

Please read **[CONTRIBUTING.md](CONTRIBUTING.md)** and **[AGENTS.md](AGENTS.md)** before starting substantial work. Contributions should extend shared architecture where practical rather than creating application-specific parallel implementations.

If you want to help push cross-platform application execution forward, issues, testing, compatibility research and code contributions are welcome.

## Licensing

Mosaic uses a dual-licensing model for code whose copyright holders have granted the necessary rights:

- **Community releases:** Mosaic-owned source is available under **GNU Affero General Public License v3.0 only (`AGPL-3.0-only`)**.
- **Commercial:** authorized licensors may grant separate commercial/enterprise rights under [`LICENSE-COMMERCIAL.md`](LICENSE-COMMERCIAL.md) and an applicable Order Form.
- **Private Preview:** non-public prerelease/testing builds may be supplied under [`LICENSE-PRIVATE-PREVIEW.md`](LICENSE-PRIVATE-PREVIEW.md).

Third-party components retain their original licenses in every distribution channel. See [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md), [`docs/LICENSING.md`](docs/LICENSING.md), and the material under `third_party/licenses/`.

See [`docs/DUAL_LICENSING.md`](docs/DUAL_LICENSING.md) for the complete project policy.

## Trademarks

Mosaic is an independent project and is not affiliated with or endorsed by Apple, Microsoft, Google, the Linux Foundation, FreeCAD, RPCS3 or their respective maintainers.

Apple, macOS, iOS, iPadOS and Xcode are trademarks of Apple Inc. Windows is a trademark of the Microsoft group of companies. Android is a trademark of Google LLC. Linux® is the registered trademark of Linus Torvalds in the U.S. and other countries. Other names and marks belong to their respective owners.

## Star History

<a href="https://www.star-history.com/?repos=ctrlzer0%2Fmosaic&type=date&legend=top-left">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/chart?repos=ctrlzer0/mosaic&type=date&theme=dark&legend=top-left" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/chart?repos=ctrlzer0/mosaic&type=date&legend=top-left" />
   <img alt="Star History Chart" src="https://api.star-history.com/chart?repos=ctrlzer0/mosaic&type=date&legend=top-left" />
 </picture>
</a>

Platform logos are used for identification only.
