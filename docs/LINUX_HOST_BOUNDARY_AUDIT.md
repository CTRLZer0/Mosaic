# Linux host boundary audit

Status: **static audit snapshot for the dormant WS-8 scaffold (2026-12-15)**.

This audit records concrete host-boundary findings that a future Linux host port must resolve before the activation gate in `docs/MULTIPLATFORM_HOST_ROADMAP.md` can be considered met. It is a static source survey performed on Windows; no Linux build or runtime test was available, and nothing in this document claims Linux application support.

Scope of the scan: `src/` guest-facing modules, excluding `src/platform/**`, `src/compatibility/shims/ios/**` and tests. Host-specific subdirectories `src/runtime/src/windows/` (81 files), `src/appkit/src/windows/` (2 files) and `src/vfs/src/windows/` (1 file) were counted separately because they are already host-specific implementations living outside `src/platform`.

## Summary

- 44 non-test guest-facing source/header files include a host or Apple-framework header directly (`windows.h`, `unistd.h`, `pthread.h`, `dlfcn.h`, `sys/mman.h`, `sys/socket.h`, `mach/`, `xpc/`, `dispatch/`, `UIKit`, `AppKit`, `TargetConditionals`, and similar).
- Platform preprocessor branches (`_WIN32`, `__APPLE__`, `__linux__`) also appear outside `src/platform`: `runtime` 51, `legacy32` 51, `core` 14, `objc` 12, `appkit` 11, `vfs` 10, `process` 9, `exec` 9, `diagnostics` 8, `loader` 5, `packaging` 5, `graphics` 3, `xpc` 2, `foundation` 1, `installer` 1.
- `src/windowserver`, `src/input`, `src/media`, `src/launchservices` and `src/nib` are host-neutral in this scan (they refer to UIKit/AppKit only in comments or semantic guest models). They are the cleanest modules to preserve while extracting contracts.

Direct host-include files by module (non-test, outside platform and Windows-specific subdirectories):

| Module | Files | Representative examples |
|---|---:|---|
| `runtime` | 16 | `ApplicationRuntime.cpp`, `ApplicationPreparation.cpp`, `ThreadLocalVariables.cpp`, `UserlandEnvironment.cpp`, `providers/common/MosaicProviderStdio.h` |
| `exec` | 4 | `ScriptedRegions.cpp`, `DynarmicAArch64GuestExecutor.cpp`, `tests` excluded |
| `process` | 4 | `NetworkPolicy.h`, `NetworkPolicyC.h`, `CommandBuiltinsSystem.cpp`, `CommandBuiltinsWrite.cpp` |
| `xpc` | 4 | `GuestIPC.h`, `ServiceBroker.h`, `BootstrapCompat.h`, `ServiceTransport.h` |
| `appkit` | 3 | `HeadlessWindowPresenter.cpp`, `UIKitWindowPresenter.mm`, `CocoaWindowPresenter.mm` |
| `legacy32` | 3 | `src/host/Legacy32HostServices.cpp`, `Darwin32Syscall.cpp`, `Legacy32SocketTable.cpp` |
| `core` | 2 | `AtomicFile.cpp`, `SurfaceSlotFile.cpp` |
| other modules | 1 each | `aot` (`AOTExecutionProvider.cpp`), `diagnostics` (`RunSession.cpp`), `foundation` (`GuestProcessContext.mm`), `graphics` (`MetalBridge.mm`), `loader` (`AppleProtectedImageMaterializer.cpp`), `objc` (`RuntimeBridge.cpp`), `packaging` (`CpioExtractor.cpp`), `vfs` (`AppleDiskUnpacker.cpp`) |

## Concrete findings and required boundary work

### 1. AppKit host runtime is embedded in the guest AppKit module

- `src/appkit/src/PlatformWindowPresenter.h:18-22` defines the presenter interface and `PlatformWindowBackend::{Headless,UIKit,Cocoa,Win32}` inside `appkit`, not below `src/platform`.
- `src/appkit/CMakeLists.txt` adds `src/platform/windows/windowing/Win32WindowPresenter.cpp` directly to `mosaic_appkit` on `WIN32` and links `user32` there.
- `src/appkit/src/AppKitCompat.cpp:18-23,511-514,556-600` branches directly on `_WIN32` to call `Win32AppKitRuntime` (`initializeWin32AppKitRuntime`, `runWin32ApplicationMain`, `allocateWin32AppKitObject`, `dispatchWin32AppKitMessage`). `src/appkit/src/windows/Win32AppKitRuntime.cpp` includes `<windows.h>` and is two files/headers inside the guest module.
- On Linux today, `src/appkit/src/HeadlessWindowPresenter.cpp:15-38,67-69` is selected by the generic non-Windows/non-Apple guard: every create call returns `nullptr`, while `present()` still increments `presentedWindowCount_`. `AppKitCompat.cpp:560` reports `Unsupported` for application main on non-Windows hosts.
- **Boundary work:** move the presenter interface and backend selection into a host contract, keep guest `NSWindow`/`NSView` semantics in AppKit/WindowServer, and implement a Linux backend reporting honest capabilities (no-op headless must not look like a presented window).

### 2. Graphics backend discovery is split across guest and platform modules

- `src/graphics/src/GraphicsBridge.cpp:356-365` defines all non-Apple/non-Windows fallbacks (`native*Available` return `false`, `resolveBackendSymbol` returns `nullptr`, `nativeMetalDevice` returns `nullptr`). Linux therefore fails closed honestly, but the branch lives in the guest graphics module.
- `src/platform/windows/graphics/Win32GraphicsProviders.cpp:94-119` defines the guest `mosaic::graphics::GraphicsBridge` static methods for Windows, creating a link-time coupling between `src/platform` and `src/graphics` namespaces.
- **Boundary work:** keep guest GraphicsBridge policy in `src/graphics`, expose a backend capability/presentation contract from `src/platform`, and add Linux discovery (EGL/OpenGL first, Vulkan translation later) without editing guest policy files for each host.

### 3. Runtime host leakage is the largest gap

- `src/runtime/src/ApplicationPreparation.cpp:35-59` includes 25 `windows/Win32*Provider.h` headers directly, and `src/runtime/src/ApplicationRuntime.cpp:43-47` does the same for runtime providers.
- `src/runtime/src/ApplicationRuntime.cpp`, `ApplicationPreparation.cpp`, `DynamicRuntimeAdapter.cpp`, `ApplicationRuntimeSwiftUI.cpp` and `providers/**` include `<dlfcn.h>`, `<unistd.h>`, `<fcntl.h>`, `<pthread.h>`, `<sys/utsname.h>` and similar POSIX headers directly, with 51 `_WIN32`/`__APPLE__` branches in `runtime/src` alone (excluding `windows/`).
- `src/runtime/src/windows/` contains 81 files implementing Darwin framework/compatibility providers against Win32/NT. None of that is reusable on Linux without a host-neutral Darwin substrate.
- `src/runtime/src/ThreadLocalVariables.cpp:3-4,26-33,72-73,152-160` uses `pthread_key_*` directly on `aarch64` and returns explicit `Unsupported` for non-aarch64 non-Windows; `src/runtime/providers/common/MosaicProviderStdio.h:22-30` directly uses `pipe`, `dup2`, `pthread` and `dlfcn`.
- **Boundary work:** keep Darwin guest framework semantics in runtime/compatibility modules, move process/threading/filesystem/dynamic-loading operations behind host contracts, and build a dedicated Linux provider layer rather than copying Windows providers.

### 4. Direct filesystem and socket host calls in core/process/diagnostics

- `src/core/src/AtomicFile.cpp:14-20` and `src/core/src/SurfaceSlotFile.cpp:22-34` include `<windows.h>` or POSIX `<fcntl.h>/<sys/mman.h>/<unistd.h>` and implement host file/mmap operations directly inside `core`.
- `src/diagnostics/src/RunSession.cpp:22-26,59,208,275,319,358,368,406` directly calls POSIX `openat`/`fstat`/`flock`-style operations inside diagnostics.
- `src/process/src/CommandBuiltinsSystem.cpp:22,183` and `CommandBuiltinsWrite.cpp:20,336` use POSIX `unistd.h`/`sys/stat.h` with `_WIN32` branches.
- `src/process/include/mosaic/process/NetworkPolicy.h:16` and `NetworkPolicyC.h:15-21` include `<sys/socket.h>`, `<arpa/inet.h>` and `<netinet/in.h>` in public headers. Windows builds rely on the global `src/platform/include/compat-win` include shim; Linux would compile these host headers directly.
- **Boundary work:** route file backing, memory mapping, directory metadata and socket/polling primitives through explicit host contracts (filesystem, memory, networking/polling). Do not let Linux simply inherit direct POSIX calls inside guest modules.

### 5. Silent-success fallbacks that must be replaced or made fail closed

These are the most dangerous behaviors to carry into a Linux port because they can make a missing facility look functional:

- `src/foundation/src/FoundationOverlay.cpp:62-78`: the non-Apple implementation returns `core::Status::ok()` from `setGuestMainBundle` and `setGuestProcessArguments` while doing nothing. Linux would silently accept guest process identity setup without applying it.
- `src/platform/src/AudioOutput.cpp:25,187-191`: non-Apple hosts fall back to `NullAudioOutputSink`, which reports successful open/start/submit and completes submission tokens without producing audio. It must be replaced by a real Linux sink or an explicit unsupported failure before any audio capability is claimed.
- `src/appkit/src/HeadlessWindowPresenter.cpp:15-38,67-69`: returns null windows/views but increments `presentedWindowCount_` on `present()`.
- `src/platform/src/DarwinCompatStubs.cpp:35-45`: `mach_port_deallocate` returns `KERN_SUCCESS`, `xpc_retain`/`xpc_release` are no-ops (other entry points fail explicitly with `KERN_INVALID_RIGHT`/`BOOTSTRAP_UNKNOWN_SERVICE`/`nullptr`). These are loader-safe stubs, not a Linux Mach/XPC substrate.
- Positive examples already failing closed: `src/graphics/src/GraphicsBridge.cpp:356-365` reports all unavailable; `src/exec/src/ScriptedRegions.cpp:35-37` reports no debugger on non-Apple; `src/runtime/src/ThreadLocalVariables.cpp:72-73` returns `Unsupported` for non-aarch64 non-Windows.

### 6. VFS, Objective-C, Foundation and XPC boundaries

- `src/vfs/src/windows/WindowsPathCodec.cpp` is host-specific Windows filename codec code under `src/vfs`, but `mosaic_add_module` globs `src/vfs/src/*.cpp` recursively so it compiles on every host (pure standard C++ today); the Windows rule belongs behind a host filesystem contract eventually.
- `src/vfs/src/AppleDiskUnpacker.cpp:43-45` includes POSIX host file headers directly and has `_WIN32` branches at lines 447+; `src/process/src/ApplicationBundle.cpp:15-16,33,135,162` uses CoreFoundation only on Apple with a generic fallback.
- `src/foundation/src/GuestProcessContext.mm:15` uses `pthread.h` and Objective-C Foundation code, but `.mm` files are only added to modules on `APPLE`; on Linux the portable Objective-C runtime branch in `src/objc/src/RuntimeBridge.cpp` exists, while Foundation guest process context is absent.
- `src/objc/include/mosaic/objc/WindowsHostRuntime.h` is a Windows-only public header in the guest objc module, and `src/objc/CMakeLists.txt` links libobjc2 only for `WIN32`; Linux needs an explicit Objective-C runtime host decision.
- `src/xpc/include/mosaic/xpc/{GuestIPC,ServiceBroker,ServiceTransport,BootstrapCompat}.h` include `<dispatch/dispatch.h>`, `<mach/mach.h>`, `<xpc/xpc.h>` and `<servers/bootstrap.h>`. On non-Apple hosts these resolve through `src/platform/include/compat`, which is guest ABI scaffolding rather than a working IPC transport. Linux needs a real local IPC/XPC substrate before XPC services can work.

### 7. Pre-existing Linux branches outside `src/platform`

- `src/legacy32/src/host/Legacy32HostServices.cpp` already has `_WIN32`/POSIX branches plus `__linux__` `getrandom` support (`:23,143`), and `src/legacy32/src/Darwin32Syscall.cpp` has Linux `stat` timestamps (`:490`). This is a useful seed, but as a host adapter it lives in `legacy32` rather than `src/platform`; migrate reusable pieces only when WS-8 is activated and keep behavior covered by deterministic tests.
- `src/exec/src/NativeJITProvider.cpp` reports available on any non-Apple aarch64 host (including Linux aarch64); on x86_64 Linux it reports unavailable and `ExecutionPlanner.cpp` falls back to the same desktop provider ordering used by Windows. No Linux-specific execution provider policy has been validated.

## Current dormant scaffold status

- `src/platform/linux/include/mosaic/platform/linux/HostScaffold.h` and `src/HostScaffold.cpp` encode the reserved facility list above as a deterministic manifest. Every entry is `ScaffoldState::Dormant` with `hostAvailable = false`; the contract test `tests/unit/platform_linux_scaffold_test.cpp` fails if the scaffold claims an unimplemented facility or drops a boundary note.
- `src/platform/linux/CMakeLists.txt` is opt-in via `MOSAIC_BUILD_LINUX_HOST_SCAFFOLD=ON` on Linux only; default builds add no Linux targets or dependencies.
- Shared host contracts already exercised by `tests/unit/platform_host_contracts_test.cpp` cover memory allocation/protection/mapping, page rounding, host path normalization, process id and environment access. `Crypto.cpp` declares its existing Linux OpenSSL Crypto dependency in `src/platform/CMakeLists.txt`.
- Remaining activation blockers are unchanged: mobile runtime maturity gate, Linux Darwin/libSystem substrate, host-neutral extraction of the leaks above, Wayland/X11/graphics/audio backends, and Linux CI/device-independent validation. Do not claim Linux host support until those are implemented and tested on Linux.
