# ADR 0001: Hybrid CMake + SwiftPM build system with a C++20/Objective-C++ core

- **Status:** accepted
- **Date:** 2026-08-22

## Context

Mosaic combines low-level components such as the Mach-O loader, x86_64→ARM64 DBT, and VFS with highly dynamic Objective-C compatibility layers and Swift overlays. The project therefore needs a build system that can handle mixed C/C++/Objective-C/assembly sources, is easy to automate in CI, and does not prevent future Swift package integration.

## Decision

1. Use **CMake ≥ 3.28 + Ninja** as the root build system for all code under `src/` and for C++ tests.
2. Enable the `C`, `CXX`, `OBJC`, and `OBJCXX` languages, with C++20 as the C++ language standard.
3. Use **SwiftPM** for Swift code under `swift/MosaicKit`, integrated through Xcode or as a separate build step. Do not place a root-level `Package.swift`, avoiding conflicts with the CMake project structure.
4. Keep a monorepo layout with one static target per module (`mosaic_<name>`, alias `mosaic::<name>`), created through the `mosaic_add_module` helper in `cmake/MosaicModules.cmake`.
5. Keep the DBT backend optional (`MOSAIC_BUILD_DBT=OFF` by default) until x86_64 translation becomes part of the active roadmap.

## Consequences

- Reproducible command-line builds on macOS and in Linux/macOS CI runners.
- Modules remain decoupled, with dependencies declared explicitly through the helper's `DEPS` field.
- Generating an Xcode project for debugging remains possible through `cmake -G Xcode`.
