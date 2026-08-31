# ADR 0019 — Legacy iOS ARM32 is an AOT compatibility personality

## Status

Accepted for experimental implementation.

## Context

Modern iOS devices execute AArch64 code and no longer provide a native ARMv7
userspace. Mosaic nevertheless wants to launch historical iOS/iPadOS
applications without introducing a second application runtime, a permanent CPU
emulator, or a growing collection of application-specific framework shims.

Mosaic already owns the facilities that should remain authoritative for an
application regardless of source architecture: bundle/library management,
per-application VFS and AppData, isolated runner generations, signing and
staging, lifecycle supervision, WindowServer, IOSurface presentation, input
transport, diagnostics and resource accounting.

LiveContainer/LiveExec32 is an Apache-2.0 project that demonstrates useful
solutions for historical Darwin32 structures and bidirectional Objective-C
proxying. It also contains a generator used to obtain iOS 10 Objective-C method
signatures because public types such as `NSInteger`, `NSUInteger` and `CGFloat`
have different ABI widths between ARM32 and ARM64. Mosaic reuses selected
Apache-2.0 material and ideas with attribution, but its execution architecture
is intentionally different.

## Decision

### 1. ARM32 execution is AOT-only

Mosaic will not use a JIT to execute ARMv7/ARMv7s applications.

Preparation lifts ARM/Thumb/Thumb-2 guest basic blocks to AArch64 ahead of time
and stores the result in a signed, immutable, file-backed AOT32 artifact. Runtime
execution may enter only code that already exists in that artifact.

The runtime must not contain an ARM instruction translator or allocate writable
and executable code pages in response to guest execution.

### 2. AOT32 preserves guest control-flow identity

Each translated block records:

- guest PC and ARM/Thumb mode;
- guest byte range;
- offset and size of the translated AArch64 block;
- fixed exits to direct blocks or runtime thunks.

Indirect branches go through a precompiled dispatcher that resolves the target
against the immutable guest-PC-to-host-block table. Syscalls, Objective-C,
framework calls and faults use fixed thunk classes. They do not trigger code
generation.

Within translated blocks, the compiler should keep guest register values in
AArch64 registers and use native NZCV semantics where equivalent. Full guest
state is synchronized only at ABI/runtime boundaries where required.

### 3. Legacy32 is a personality over existing Mosaic services

ARM32 guests reuse, rather than duplicate:

- Mosaic VFS and sandbox policy;
- AppData and application containers;
- runner slot/generation isolation;
- AOT cache metadata, validation, signing and staging;
- WindowServer, SurfaceSlot/IOSurface and Metal composition;
- Input Ring and touch/trackpad/keyboard engines;
- lifecycle, crash reporting, logging, quarantine and resource accounting.

The ARM32 subsystem owns only architecture-dependent concerns: Mach-O32
inspection, guest address representation, Darwin32 ABI structures, AOT lifting,
32↔64 call marshalling and the legacy iOS personality.

### 4. The guest sees a coherent legacy iOS environment

The default personality models the last 32-bit iOS family around iOS 10.3.4.
Version and feature checks therefore take historically valid code paths instead
of exposing modern APIs that the original process could never have seen.

Host frameworks are forwarded when their public semantics still exist. Mosaic
adds compatibility implementations only when an API needed by the historical
contract was removed or materially changed; integer/pointer/CGFloat width
conversion alone is handled by the ABI bridge and is not a reason to create a
framework shim.

### 5. Objective-C compatibility is signature-driven

Mosaic will not generate a parallel UIKit/Foundation shim class for every
selector.

For a call crossing the architecture boundary the bridge obtains:

1. the ARM32 method signature from the legacy ABI catalog;
2. the actual host method signature from the ARM64 Objective-C runtime;
3. parsed layouts for both ABIs;
4. an AOT/precomputed marshalling plan for arguments and the return value.

Guest objects, classes, selectors and blocks are associated with their host
counterparts through a generation-local proxy registry. Guest subclasses and
method overrides can be entered from the host through `AOT32GuestInvoker`,
which can only dispatch to pretranslated code.

Variadic calls require an explicit format/ABI strategy and must never be
silently treated as fixed-arity calls.

### 6. Selective LiveExec32 reuse

Pinned reference:
`LiveContainer/LiveExec32@467edd814ba4a52f5785e6c10518b73be26b2259`.

The following may be adapted under Apache-2.0 with provenance retained:

- historical Darwin32 structure definitions and layout knowledge;
- the guest↔host Objective-C proxy model;
- the iOS 10 method-signature catalog/generator approach;
- ABI observations needed to validate guest/host conversions.

The following are deliberately not adopted:

- Dynarmic/JIT execution;
- JIT register/page-table ownership;
- runtime code generation;
- generated GuestFramework/HostFramework shim trees;
- application/container lifecycle from the reference project.

Mosaic's VFS, AOT engine, WindowServer, input, process lifecycle and runtime
remain authoritative.

Complete attribution and the upstream Apache-2.0 license are kept under
`docs/LICENSING.md` and `third_party/licenses/LiveExec32-Apache-2.0`.

### 7. Compatibility is validated against real applications

An open-source ARMv7-capable application is used as a compatibility oracle and
regression corpus. The first target is ScummVM's iOS backend because it exercises
`UIApplicationMain`, UIKit window/controller lifecycle, Foundation filesystem,
GCD/threading, OpenGL ES/CAEAGLLayer, input and application state without
requiring a second guest JIT.

No ScummVM-specific runtime behavior is permitted. Findings from the oracle must
be generalized into loader, ABI, personality or framework contracts and covered
by tests.

## Consequences

- Application launch has an explicit preparation cost, but runtime execution has
  no translation latency and needs no JIT entitlement/path.
- The AOT artifact becomes part of the compatibility cache key and must be
  regenerated when source bytes, translator version, ABI catalog or personality
  version changes.
- Objective-C compatibility scales primarily with accurate ABI metadata rather
  than the number of handwritten selectors.
- Unsupported instructions/signatures fail during preparation whenever they can
  be determined statically, producing actionable diagnostics before a runner is
  acquired.
- Correctness of Darwin32 data structures and Apple ARM call conventions is a
  hard compatibility boundary and requires dedicated layout/contract tests.
