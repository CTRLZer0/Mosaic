# Multiplatform Host Runtime Roadmap

> Status: **Dormant / future direction**
>
> This document reserves a future architectural direction for Mosaic. It is not an active implementation workstream and must not compete with the current iOS/iPadOS compatibility goals. The current Linux scaffold is still dormant/scaffold-only: see `docs/LINUX_HOST_BOUNDARY_AUDIT.md` and `src/platform/linux/README.md`.

## Why this exists

Mosaic is currently focused on running macOS applications on iOS and iPadOS without booting a macOS virtual machine or shipping a macOS system image. As the project matures, the same guest-side compatibility work can potentially support non-Apple hosts as well.

The long-term model is:

```text
macOS application
       |
       v
+-------------------+
|   Mosaic Runtime  |
+---------+---------+
          |
   +------+------+------+
   |             |       |
 iOS/iPadOS    Linux   Windows
```

The important idea is not to create separate Mosaic forks for each host. The objective is to make the macOS guest runtime host-agnostic, with small platform adapters below it.

## Activation gate

Do **not** resume this work merely because a Linux or Windows prototype becomes attractive.

The multiplatform effort should be reactivated only after the mobile runtime is mature enough that ordinary supported macOS applications can be launched and used reliably without repeatedly adding application-specific hacks.

A reasonable activation gate is all of the following:

- stable Mach-O loading, fixups, dependency resolution and runtime startup;
- mature Objective-C, Foundation and AppKit compatibility for representative applications;
- reliable process isolation and application sandboxing;
- stable input, windowing, clipboard, filesystem and networking behavior;
- graphics paths sufficiently complete for representative AppKit, Qt and OpenGL applications;
- compatibility work driven primarily by reusable framework coverage rather than per-application patches;
- automated compatibility diagnostics and regression tests good enough to detect host-neutral regressions.

Until that point, new Linux/Windows code should remain scaffold-only.

## Architectural invariant

Guest-facing modules must not depend directly on host UI, graphics, process or filesystem APIs.

Bad:

```text
AppKit -> UIKit
AppKit -> Win32
AppKit -> Wayland
```

Desired:

```text
AppKit -> Mosaic host contract -> UIKit / Wayland / Win32
```

The same rule applies to process execution, virtual memory, threading, signals, time, networking, clipboard, audio, display enumeration and graphics presentation.

The host operating system should be an implementation detail below `src/platform`.

## Proposed source layout

```text
src/
  core/
  loader/
  routing/
  objc/
  foundation/
  appkit/
  nib/
  vfs/
  process/
  compatibility/
  xpc/
  launchservices/
  input/
  windowserver/
  graphics/
  media/
  exec/
  aot/
  dbt/
  runtime/

  platform/
    common/
    ios/
    linux/
    windows/
```

`platform/common` should contain host contracts and small host-neutral helpers only. It must not become a dumping ground for guest framework behavior.

## What can remain shared

Large parts of Mosaic should remain common across hosts:

- Mach-O parsing and mapping;
- chained fixups and legacy dyld fixups;
- code-signature parsing and compatibility policy;
- bundle and resource discovery;
- dependency inspection and routing;
- Objective-C guest ABI handling;
- Foundation compatibility implemented by Mosaic;
- AppKit semantics and state machines implemented by Mosaic;
- NIB/storyboard compatibility logic where host-neutral;
- LaunchServices guest behavior;
- guest VFS namespace and container model;
- compatibility database and diagnostics;
- AOT/DBT planning and translation infrastructure;
- application profiles and execution planning.

Host-specific implementations should be limited to the actual facilities required to realize those semantics.

## Host contracts to introduce when work resumes

The exact C++ API should be designed only when implementation restarts, but the boundary should cover at least these areas.

### Memory and process

- virtual memory reserve/map/protect/unmap;
- executable memory policy;
- process creation and termination;
- thread creation and TLS;
- signals/exceptions and crash translation;
- monotonic and wall clocks;
- host page-size and architecture discovery.

### Filesystem and environment

- backing storage for Mosaic VFS;
- file descriptors / handles;
- directory enumeration;
- permissions and metadata;
- temporary storage;
- environment and path translation;
- host file picker integration where needed.

### Windowing and input

- window creation and destruction;
- surface ownership;
- move/resize/scale events;
- keyboard, pointer and touch-like input normalization;
- menus;
- clipboard/pasteboard synchronization;
- display enumeration and DPI/scale reporting;
- drag and drop later.

### Graphics and media

- presentation surfaces;
- GPU device and queue abstraction only where required by the guest graphics layer;
- OpenGL compatibility backend;
- Metal translation path in a later phase;
- audio input/output;
- media decode/encode integration only through explicit capability interfaces.

### Networking and IPC

- sockets and polling primitives;
- local IPC transport;
- XPC transport substrate;
- hostname and interface discovery;
- host proxy/DNS integration where appropriate.

## Darwin compatibility layer

The largest difference between iOS and non-Apple hosts is that iOS already provides an XNU/Darwin environment. Linux and Windows do not.

A desktop host therefore needs a Darwin ABI substrate below the existing framework compatibility layers. At minimum this eventually includes the portions of:

- Mach semantics used by supported applications;
- BSD/libSystem behavior;
- pthread and synchronization behavior;
- dispatch primitives;
- Darwin filesystem/process conventions;
- signals, exceptions and thread-local state;
- dynamic loader interactions not already owned by Mosaic;
- selected XPC/Mach IPC behavior.

This does **not** imply shipping proprietary macOS binaries or a macOS system image. Mosaic should continue to favor its own compatibility implementations, legally redistributable open-source components, and clean interfaces.

## Darling and other prior art

Darling is important prior art because it demonstrates that macOS/Darwin user-space compatibility on Linux is practical without running a complete macOS VM.

When this work resumes, evaluate Darling and upstream open-source XNU components as references or possible reusable building blocks, subject to:

- license compatibility with Mosaic's AGPL-3.0-only distribution;
- provenance review;
- architectural fit;
- maintenance burden;
- avoiding unnecessary dependence on a separate compatibility stack.

Do not copy or vendor code merely because it exists. First determine whether Mosaic already implements the relevant behavior more cleanly or whether a small compatibility adapter is sufficient.

## Host order

### Phase 1: Linux

Linux should be the first non-Apple host.

Reasons:

- Unix/POSIX process and filesystem semantics are closer to Darwin;
- memory mapping, sockets, signals and pthread behavior have natural host primitives;
- Wayland/X11 and Vulkan/OpenGL provide practical presentation targets;
- Darling provides useful prior art for the difficult Darwin substrate;
- same-architecture binaries can potentially execute without CPU emulation once the ABI/runtime boundary is complete.

Initial target matrix:

```text
macOS x86_64 -> Linux x86_64 : native guest instructions where possible
macOS arm64  -> Linux arm64  : native guest instructions where possible
cross-arch                       : Mosaic DBT/AOT path
```

The first Linux milestone should be a CLI program, not a GUI application.

Example future command:

```text
mosaic ./hello-macos
```

The success criterion is loading and executing a minimal Mach-O program through Mosaic's loader and Darwin compatibility substrate.

### Phase 2: Windows

Windows should follow only after host boundaries have been validated on Linux.

Windows introduces a larger semantic gap:

- NT handles instead of Unix file descriptors;
- different process, signal and exception behavior;
- different virtual-memory details;
- Win32/window-compositor integration;
- D3D12/Vulkan presentation choices;
- additional path, permission and filesystem translation.

The Windows port should consume the same host contracts proven by Linux rather than adding Windows conditionals throughout guest modules.

## Graphics strategy

Graphics is expected to be one of the hardest portable areas.

### AppKit/windowing

AppKit guest semantics should remain shared. Only presentation changes:

```text
Mosaic AppKit / WindowServer
          |
          v
Host window contract
   |             |
UIKit       Wayland/X11       Win32
```

### OpenGL

OpenGL compatibility should be treated as a portable guest API with host backends. Linux may use native OpenGL or a Vulkan-based translation path; Windows may use an appropriate OpenGL/Vulkan/D3D translation layer depending on measured compatibility and maintenance cost.

### Metal

Metal must be considered a separate long-term project.

Potential future work includes:

- translating Metal API semantics to Vulkan and/or D3D12;
- handling `metallib` and shader translation where legally and technically possible;
- reproducing resource, synchronization and presentation semantics;
- capability reporting that fails honestly when unsupported behavior cannot be implemented.

Do not make Metal support a prerequisite for the first desktop milestones.

## Swift and SwiftUI

Objective-C/AppKit applications are the preferred initial desktop target because Mosaic already owns much of the required framework compatibility surface.

Swift runtime compatibility can be introduced incrementally where redistributable runtime components and stable ABI behavior make it practical.

SwiftUI should be considered a later milestone. It depends on substantially more Apple runtime/framework behavior and should not block AppKit, Qt or command-line compatibility.

## Proposed milestones after reactivation

### MP0 - Host boundary audit

- identify every direct UIKit/iOS/XNU dependency in guest-facing modules;
- classify each dependency as guest semantics or host facility;
- create explicit host contracts;
- keep iOS behavior unchanged.

### MP1 - Linux loader smoke test

- build core/loader/runtime on Linux;
- parse and map a minimal same-architecture Mach-O executable;
- establish entry-point execution;
- provide diagnostics for every missing Darwin dependency.

### MP2 - Minimal Darwin/libSystem substrate

- memory and thread primitives;
- basic files and sockets;
- time and environment;
- synchronization;
- enough dynamic-loader/runtime behavior for CLI fixtures.

### MP3 - Objective-C + Foundation

- Objective-C guest runtime path operational;
- Foundation console fixtures;
- bundle/resource handling;
- regression parity with equivalent mobile fixtures.

### MP4 - Window system

- first AppKit window;
- host input normalization;
- menus and clipboard;
- Wayland first, X11 fallback if useful.

### MP5 - Real application compatibility

- Qt/Cocoa application startup;
- OpenGL presentation;
- representative application test suite;
- application sandbox/container parity.

### MP6 - Linux packaging

- stable CLI and desktop launcher;
- installation/runtime layout;
- compatibility reports;
- reproducible builds and CI.

### MP7 - Windows host

- implement the existing host contracts on Win32/NT;
- bring CLI fixtures to parity first;
- then AppKit/windowing and graphics.

### MP8 - Cross-architecture and advanced graphics

- reuse Mosaic DBT/AOT for cross-architecture execution;
- optimize hot paths;
- investigate Metal translation;
- expand Swift compatibility.

## Explicit non-goals for the dormant scaffold

This scaffold must not:

- claim Linux or Windows application support;
- add active Linux/Windows build targets;
- add empty compatibility implementations that silently return success;
- introduce per-host conditionals into guest-facing framework code;
- slow down or destabilize the iOS/iPadOS runtime;
- require developers to maintain unused desktop dependencies today;
- change the current mobile-first roadmap priority.

## Current dormant scaffold artifacts

The Linux area now has deterministic, non-runtime scaffold artifacts while remaining dormant:

- `src/platform/linux/include/mosaic/platform/linux/HostScaffold.h` and `src/HostScaffold.cpp` — a manifest of reserved host facilities, all labeled `Dormant` with `hostAvailable = false`; this is a scaffold state contract, not the final backend ABI;
- `src/platform/linux/CMakeLists.txt` — opt-in `mosaic_platform_linux_scaffold` target guarded by `MOSAIC_BUILD_LINUX_HOST_SCAFFOLD=ON` on Linux; default mobile/desktop builds do not add it;
- `tests/unit/platform_linux_scaffold_test.cpp` and `tests/unit/platform_host_contracts_test.cpp` — deterministic tests for the scaffold manifest and existing shared host contracts;
- `docs/LINUX_HOST_BOUNDARY_AUDIT.md` — concrete static audit of direct host dependencies and silent-success fallbacks that must be removed before Linux work can activate.

These artifacts do not enable Linux execution, windowing, graphics or audio and do not satisfy any item of the activation gate above.

## Resume checklist

When the activation gate is reached, start here:

1. Re-read this document and the current architecture ADRs.
2. Audit `src/platform`, `src/appkit`, `src/windowserver`, `src/graphics`, `src/process`, `src/vfs`, `src/runtime` and `src/exec` for host leakage.
3. Run the full mobile compatibility suite and capture a baseline before refactoring.
4. Design host contracts from observed requirements, not speculative general-purpose abstractions.
5. Keep the iOS backend as the reference implementation while extracting interfaces.
6. Bring up Linux with a command-line fixture before windowing.
7. Add Windows only after Linux proves that the shared boundary is real.
8. Keep unsupported guest APIs explicit and diagnostic; never fabricate compatibility success.

## Success definition

The long-term goal is reached when the same macOS application bundle can be consumed by the same Mosaic guest runtime and only the platform backend changes:

```text
                 macOS .app
                     |
                     v
             +----------------+
             | Mosaic guest   |
             | runtime        |
             +-------+--------+
                     |
             host contracts
           /         |        \
          v          v         v
     iOS/iPadOS    Linux     Windows
```

At that point Mosaic is no longer merely a mobile macOS compatibility experiment. It becomes a host-independent macOS application compatibility runtime, while preserving the mobile implementation that motivated the project.
