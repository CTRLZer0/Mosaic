# MosaicJIT
## Embedded Debug-JIT Architecture for Mosaic on iOS and iPadOS

**Status:** Architecture Addendum  
**Project:** Mosaic  
**Component:** MosaicJIT  
**Revision:** 0.1  
**Date:** 2026-08-22

---

## 1. Purpose

MosaicJIT is the JIT-enablement subsystem of Mosaic.

Its goal is to allow the main Mosaic runtime to obtain JIT execution capability on supported iOS/iPadOS environments **without requiring Mosaic itself to possess a private `dynamic-codesigning`-style entitlement**.

The preferred stock-device design uses the debugger-based JIT path already demonstrated by projects such as StikJIT.

> **Mosaic remains one installed application, but JIT activation is performed by a second process embedded inside the Mosaic bundle.**

This avoids requiring the user to install or manually launch a separate JIT application.

---

## 2. Packaging Model

```text
Mosaic.app
│
├── Mosaic
│   ├── UI / Shell
│   ├── Mach-O Loader
│   ├── Framework Router
│   ├── AppKit Compatibility Layer
│   └── Guest Execution Runtime
│
└── PlugIns/
    └── MosaicJIT.appex
        ├── JIT attach coordinator
        └── StikJIT
```

From the user's perspective there is one app, one icon, and one installation.

Internally, two distinct processes exist when JIT activation is required.

---

## 3. Why a Separate Process Is Required

StikJIT enables JIT by attaching a debugger to a target process by PID, enabling the required execution state, and then detaching.

Its current documentation explicitly states that this cannot be done in-process because a process attempting to attach a debugger to itself deadlocks.

Therefore:

```text
Mosaic -> attach to Mosaic
```

is not the intended architecture.

Instead:

```text
MosaicJIT.appex
       |
       | debugger attach
       v
    Mosaic
```

provides the necessary process separation while remaining part of the same installed application.

---

## 4. Runtime Flow

```text
1. Mosaic launches
        |
        v
2. Mosaic prepares pairing / tunnel state
        |
        v
3. Mosaic verifies or mounts the Developer Disk Image
        |
        v
4. Mosaic starts MosaicJIT.appex
        |
        v
5. Mosaic passes its PID and JIT context
        |
        v
6. MosaicJIT invokes StikJIT
        |
        v
7. debugserver attaches to Mosaic
        |
        v
8. JIT execution is enabled
        |
        v
9. debugger detaches
        |
        v
10. MosaicJIT terminates
        |
        v
11. Mosaic continues guest execution
```

The personalized Developer Disk Image should not be remounted unnecessarily. StikJIT documents that a mounted DDI persists until reboot.

---

## 5. Component Responsibilities

### Mosaic Core

The main application owns:

- pairing data;
- DDI lifecycle;
- capability detection;
- target PID;
- JIT state;
- UI and diagnostics;
- guest Mach-O loader;
- executable-memory management;
- translated-code cache.

### MosaicJIT Extension

The extension should remain deliberately small:

- receive the Mosaic PID;
- access required pairing information;
- invoke the selected JIT provider;
- report status;
- detach cleanly;
- terminate after activation.

It should **not** contain the Mach-O loader, AppKit compatibility layer, graphics backends, or guest runtime.

---

## 6. JIT Provider Abstraction

Mosaic should not depend directly on StikJIT.

```cpp
class MosaicJITProvider {
public:
    virtual bool isAvailable() = 0;
    virtual bool prepare() = 0;
    virtual bool enableForProcess(pid_t pid) = 0;
    virtual JITCapabilities capabilities() = 0;
    virtual ~MosaicJITProvider() = default;
};
```

The higher-level execution architecture becomes:

```text
ExecutionProvider
│
├── DebugJITProvider
│   └── MosaicJIT.appex
│       └── StikJIT
│
├── NativeJITProvider
│   └── platform-provided JIT capability
│
├── JailbreakJITProvider
│   └── privileged execution backend
│
└── InterpreterProvider
    └── no-JIT fallback
```

This isolates Mosaic from changes in iOS, signing methods, or third-party JIT tooling.

---

## 7. Required Capabilities

The debugger-based backend requires the target Mosaic process to be debuggable.

Most importantly:

```text
get-task-allow = true
```

Apple documents `get-task-allow` as controlling whether a debugger can attach to an application, and Xcode normally adds it to development builds.

StikJIT also requires the environment needed for its RSD/debugserver flow, including pairing information and a mounted personalized Developer Disk Image.

This makes the backend primarily suitable for development, sideloaded, and similar environments rather than a conventional App Store build.

---

## 8. IPC

Communication between Mosaic and MosaicJIT should be minimal and versioned.

Example:

```c
struct MosaicJITRequest {
    uint32_t protocolVersion;
    pid_t targetPID;
    uint64_t requestID;
};
```

Potential transports include XPC or another extension-compatible IPC mechanism.

The extension should never depend on guest-loader internals.

---

## 9. State Machine

```text
Unavailable
    |
    v
NeedsPairing
    |
    v
NeedsDDI
    |
    v
Ready
    |
    v
Attaching
    |
    v
Enabled
```

Useful distinct error states:

```text
PairingFailure
TunnelUnavailable
DDIMountFailure
AttachFailure
TargetNotDebuggable
ProviderFailure
```

This is important because JIT setup behavior can vary across iOS releases.

---

## 10. Relationship With the Mach-O Loader

MosaicJIT does **not** load macOS applications.

```text
macOS Mach-O
     |
     v
Mosaic Loader
     |
     +--> segment mapping
     +--> rebasing
     +--> chained fixups
     +--> symbol routing
     +--> Objective-C registration
     |
     v
Executable guest code
     |
     v
Mosaic ExecutionProvider
     |
     +--> MosaicJIT when JIT is required
```

A future change in the JIT-enablement method should therefore not require changes to the Mach-O loader.

---

## 11. Security Boundary

JIT enablement is not a general iOS security bypass.

Mosaic must continue to treat these separately:

- application sandbox;
- code-signing policy;
- library validation;
- platform/ABI differences;
- entitlement-gated APIs;
- subprocess restrictions;
- filesystem restrictions;
- private frameworks.

MosaicJIT is an **execution provider**, not a replacement security model.

---

## 12. Performance Strategy

JIT activation should occur once per Mosaic process whenever possible.

After activation:

```text
MosaicJIT.appex -> detach -> terminate
```

Mosaic should cache:

- DDI-mounted state;
- pairing state;
- provider availability;
- translated code where valid.

The extension should not remain resident during ordinary guest execution unless a future backend specifically requires it.

---

## 13. Dependency Choice

Preferred initial implementation:

```text
MosaicJIT.appex
      |
      v
StikJIT XCFramework
```

StikJIT already provides:

- JIT enablement for another process;
- PID-based targeting;
- RSD/debugserver integration;
- DDI support;
- an embeddable XCFramework.

Its current repository is MPL-2.0 licensed, with bundled components retaining their respective licenses. Mosaic should track all imported component provenance.

---

## 14. Repository Layout

```text
Mosaic/
├── Runtime/
│   └── Execution/
│       ├── ExecutionProvider.hpp
│       ├── DebugJITProvider.cpp
│       ├── NativeJITProvider.cpp
│       └── InterpreterProvider.cpp
│
├── MosaicJIT/
│   ├── Extension/
│   ├── IPC/
│   ├── Provider/
│   └── Entitlements/
│
└── ThirdParty/
    └── StikJIT/
```

The rest of Mosaic should only depend on the generic `ExecutionProvider` interface.

---

## 15. Final Design

```text
ONE INSTALLATION
ONE USER-FACING APP
TWO PROCESSES WHEN JIT IS ENABLED
```

Concretely:

```text
Mosaic.app
│
├── Mosaic
│   └── macOS compatibility runtime
│
└── MosaicJIT.appex
    └── attach -> enable JIT -> detach
```

This gives Mosaic a modular JIT architecture without forcing the user to install or manage a separate application.

MosaicJIT should be considered a **first-class execution provider**, while remaining isolated from the guest loader and framework compatibility architecture.

---

## References

- StikDebug/StikJIT — iOS XCFramework for enabling JIT in another process through the device RSD tunnel.
- Apple Developer Documentation — debugger attachment and `get-task-allow`.
- Apple Developer Documentation — security and executable-memory entitlements.
