# Mosaic

**macOS Application Compatibility Runtime for iOS and iPadOS.**

Mosaic esegue applicazioni macOS su iPadOS/iOS sfruttando il fatto che entrambi i sistemi
condividono Darwin, Mach, ARM64, libSystem, Objective-C, Foundation, CoreGraphics, QuartzCore
e Metal. Il principio architetturale centrale:

> **Forward what already exists, translate what differs, and reimplement only what is missing.**

Mosaic non è un mini-macOS: inoltra ciò che esiste già, traduce ciò che differisce,
reimplementa solo ciò che manca.

## Layout del repository

```
├── CMakeLists.txt          Build radice (C++20 + ObjC++)
├── cmake/                  Helper CMake condivisi
├── docs/                   Whitepaper, LICENSING, WORKSTREAMS, ADR
├── src/
│   ├── core/               Utilità comuni: logging, diagnostica, result types
│   ├── loader/             Custom Mach-O loader (ARM64 / ARM64e)
│   ├── routing/            Framework routing + native Darwin forwarding
│   ├── objc/               Objective-C runtime nativo: forwarding e shim registry
│   ├── foundation/         Foundation nativa + overlay
│   ├── appkit/             AppKit compatibility layer
│   ├── nib/                NIB / storyboard compatibility
│   ├── vfs/                Virtual filesystem
│   ├── process/            Virtual process manager
│   ├── xpc/                XPC emulation/routing
│   ├── launchservices/     LaunchServices / NSWorkspace
│   ├── input/              Input, clipboard, drag-and-drop
│   ├── graphics/           Metal nativo, CoreGraphics/QuartzCore, ANGLE, MoltenVK
│   ├── media/              Pipeline audio/video
│   └── dbt/                Backend x86_64 dynamic binary translation (opzionale)
├── swift/MosaicKit/        Pacchetto SwiftPM: Swift runtime overlay
├── tools/
│   ├── api-diff/           Diff automatico API macOS ↔ iOS
│   ├── shimgen/            Generazione automatica degli shim
│   └── difftest/           Differential testing harness macOS ↔ Mosaic
├── db/                     Compatibility database (schema + seed)
├── tests/
│   ├── unit/               Test unitari (CTest)
│   └── differential/       Confronti comportamentali con macOS host
└── third_party/            Dipendenze vendored (ANGLE, MoltenVK, ...)
```

## Build

Requisiti: Xcode command line tools, CMake ≥ 3.28, Ninja, Python 3.11+ (tooling).

```bash
cmake -B build -G Ninja -DMOSAIC_BUILD_TESTS=ON -DMOSAIC_BUILD_DBT=OFF
cmake --build build
ctest --test-dir build --output-on-failure
```

Pacchetto SwiftPM:

```bash
cd swift/MosaicKit && swift build && swift test
```

## Workstream

La mappa componente → workstream → milestone è in [docs/WORKSTREAMS.md](docs/WORKSTREAMS.md).
Le decisioni architetturali sono registrate come ADR in [docs/adr/](docs/adr/).

## Licensing

Nessuna dipendenza entra nel repository senza provenance verificata:
vedi [docs/LICENSING.md](docs/LICENSING.md) e la policy in [third_party/](third_party/).
