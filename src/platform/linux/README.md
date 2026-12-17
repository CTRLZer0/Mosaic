# Linux host scaffold

Status: **dormant / scaffold-only**.

Linux is the planned first non-Apple Mosaic host once the mobile runtime reaches the maturity gate documented in `docs/MULTIPLATFORM_HOST_ROADMAP.md`. No Linux guest runtime, GUI, graphics, audio or Darwin substrate is implemented yet; do not treat anything in this directory as Linux application support.

## Current scaffold contents

- `include/mosaic/platform/linux/HostScaffold.h` — a small, host-neutral manifest of the host facilities reserved for WS-8. Every facility reports `ScaffoldState::Dormant` and `hostAvailable = false`. This is a state/audit contract, not a final backend ABI.
- `src/HostScaffold.cpp` — deterministic manifest data and lookup helpers. It performs no operating-system calls.
- `CMakeLists.txt` — opt-in CMake target guarded by `MOSAIC_BUILD_LINUX_HOST_SCAFFOLD=ON`, `UNIX`, and `NOT APPLE`; default builds do not add any Linux target or dependency.
- `../../tests/unit/platform_linux_scaffold_test.cpp` — contract test enforcing that the scaffold never claims an implemented facility or host availability.

The portable retained scene/compositing layer for future GUI hosts now lives in `src/graphics` (`SceneGraph.h`, `ScenePath.h`, `SceneCompositor.h`, `SoftwareSceneRenderer.h`); it includes vector fill/stroke rasterization, transformed text payloads and clip rectangles, and a scene text rasterizer (DirectWrite on Windows with a deterministic bitmap fallback on other hosts). `src/appkit` exposes `SceneGraphicsContext` to record CoreGraphics/AppKit drawing and text into scene shapes, and the Win32 presenter consumes all of this without platform-specific view-tree logic. A Linux X11/Wayland presenter can reuse the same scene, path, text fallback, clip and compositor logic without duplicating UI code. Linux windowing itself remains unimplemented.

The shared host boundary contract already lives in `src/platform/include/mosaic/platform/` (`Memory`, `Process`, `DynamicLoader`, `Environment`, `Path`, `Crypto`, `AudioOutput`). Their POSIX branches are the seed for Linux, but they are not a complete Linux host. Existing direct host dependencies and silent fallback hazards are catalogued in `docs/LINUX_HOST_BOUNDARY_AUDIT.md`.

## Initial implementation order when work resumes

1. command-line host only;
2. same-architecture Mach-O execution through the existing Mosaic loader;
3. minimal Darwin/libSystem substrate;
4. Objective-C and Foundation fixtures;
5. Wayland window/surface backend, with X11 fallback only if useful;
6. input, clipboard and display integration;
7. OpenGL/Qt application coverage;
8. packaging and CI;
9. cross-architecture DBT/AOT after native-architecture paths are stable.

Likely host facilities include Linux `mmap`/memory protection, pthreads, signals, sockets, epoll/poll-style waiting, filesystem backing, Wayland/X11, Vulkan/OpenGL and PipeWire or another suitable audio integration. Exact dependencies must be selected only when implementation begins.

## Opt-in scaffold build

On a Linux host, the dormant scaffold target can be configured explicitly:

```bash
cmake -S . -B build-linux-scaffold -DMOSAIC_BUILD_LINUX_HOST_SCAFFOLD=ON
cmake --build build-linux-scaffold --target mosaic_platform_linux_scaffold
```

This only builds the host-neutral manifest library; it does not add a Linux host executable or enable guest execution. `mosaic_platform` on Linux links OpenSSL Crypto because `Crypto.cpp` already requires it on non-Apple POSIX hosts.

Do not add active Linux dependencies, silent-success compatibility stubs, or application support claims while this directory remains scaffold-only.
