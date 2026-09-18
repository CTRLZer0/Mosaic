# Legacy32 / AOT32 provenance

This document is the authoritative ownership and attribution boundary for the
Legacy32 work developed in pull request #36 (`feature/native-ios-arm32`).

## Original Mosaic AOT32 work

The following architecture and implementation are original Mosaic work by
**seregonwar / Mosaic** and are licensed as Mosaic-owned source under the
repository's project license. They are **not derived from LiveExec32, unidbg,
Dynarmic, or another ARM execution backend**:

- the AOT32 artifact/container format;
- ARMv7/Thumb -> AArch64 AOT compiler architecture and future translator/emitter;
- translated block identity and dispatch contract;
- immutable guest-PC/mode -> host-block tables;
- runtime AOT32 execution boundary;
- host-to-guest `AOT32GuestInvoker` contract;
- AOT32 artifact validation, canonical table layout, overflow checks and block lookup;
- AOT-only execution policy (no runtime ARM translator, no JIT code cache, no W+X path);
- integration with Mosaic runner generations, AOT staging/signing/cache, VFS,
  WindowServer, input and lifecycle;
- Mosaic-specific Darwin32 syscall dispatch, guest address-space implementation,
  legacy personality policy and Mach-O32 integration except where a source file
  explicitly states otherwise.

Current AOT32-owned files include, at minimum:

- `src/legacy32/include/AOT32GuestInvoker.h`
- `src/legacy32/include/AOT32Image.h`
- `src/legacy32/include/Arm32Backend.h`
- `src/legacy32/src/AOT32Image.cpp`
- `tests/unit/legacy32_aot32_image_test.cpp`

Future translator, IR, optimizer, emitter, relocation, block-dispatch and runtime
executor files belong to this same original-Mosaic category unless their file
header explicitly records a third-party derivation.

## LiveContainer / LiveExec32 — Apache-2.0 adapted material

Pinned upstream reference:

`LiveContainer/LiveExec32@3f0390e1b2725a2d3c9ab6f3976650a5a295ffba`

Mosaic credits LiveExec32 only where material is actually reused or adapted.
The current intended boundary is:

| Mosaic area | Upstream contribution | Mosaic treatment |
|---|---|---|
| `Darwin32ABI.h` | historical Darwin32 structure/layout material | selected definitions adapted into fixed-width guest-only layouts |
| `ObjC32ProxyRegistry.h/.cpp` | guest↔host Objective-C proxy association model | redesigned as generation-local bidirectional maps with no JIT/Dynarmic ownership |
| `ObjC32ABICatalog.h/.cpp` | iOS 10 method-signature generator/catalog approach | signatures become data consumed by Mosaic's generic ABI bridge; no generated framework shim trees |
| Objective-C ABI validation | observations around 32/64-bit signature differences | used as compatibility evidence; Mosaic call-layout/marshalling implementation remains its own code unless a file says otherwise |

Each adapted source file must retain an explicit LiveExec32 provenance notice.
The complete Apache-2.0 license is stored at
`third_party/licenses/LiveExec32-Apache-2.0`.

Mosaic now vendors a selective compatibility snapshot under
`third_party/liveexec32-compat/`: captured iOS 10 Objective-C signatures,
framework ownership metadata, and stable bridge ABI declarations. These are
consumed as data/contracts by Legacy32 and MosaicToolchain; they do not create
an alternate execution provider. Selected GuestFramework/HostFramework
implementations may be adapted into existing Legacy32 modules when the target
file records exact upstream provenance and preserves Apache-2.0 attribution.

LiveExec32 components that remain deliberately **not** imported as execution
infrastructure include its Dynarmic executor implementation, JIT register/page-
table ownership and LiveContainer-specific lifecycle/container code. Mosaic's
DBT32 executor remains an independent integration of the pinned Dynarmic public
A32 API, while AOT32 remains original Mosaic work.

## unidbg — reference only

Pinned reference:

`zhkl0228/unidbg@3d95b6b7a4032c15d40c251db3e031e6e3cf4c3f`

unidbg is used only as a behavioral/reference source when comparing ARMv7
Mach-O and Darwin syscall ABI behavior. No AOT32 compiler, artifact, block
translator, dispatcher or runtime execution implementation is derived from it.

## Rule for future files

A source file belongs to Mosaic by default only when its implementation was
written independently for Mosaic. If code, structure definitions, algorithms,
or non-trivial implementation details are copied or adapted from another
project, that file must identify the exact upstream project/revision and retain
the applicable copyright/license notice.

Conversely, reference-only reading does not transfer authorship of independent
Mosaic code. Third-party attribution must never be broadened to cover the
original AOT32 backend merely because a reference implementation was consulted
elsewhere in the Legacy32 subsystem.
