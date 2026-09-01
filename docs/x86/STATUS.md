# x86-64 translation status

The x86-64 layer is an **experimental, fail-closed AOT backend**. Its first personality targets Intel macOS Mach-O applications on AArch64 hosts. The architecture keeps guest ISA translation, object format and guest OS personality separate so the same compiler/artifact/runtime contracts can later support ELF/Linux without forking the core.

The iOS/iPadOS path is strictly AOT-only. See [`AOT_ONLY.md`](AOT_ONLY.md) for the non-negotiable execution contract.

## Current pipeline

```text
Intel Mach-O
    |
    v
existing MachOLoader / MappedImage
    |
    v
X86_64Decoder  -- object-format independent, 15-byte bounded
    |
    v
TranslationEngine -- guest ABI profile + basic-block semantics
    |
    v
AArch64Encoder -- dependency-free Mosaic emitter
    |
    v
TranslatedAOT (.aotx)
    |  - immutable AArch64 code region
    |  - original x86 guest image payload
    |  - sorted guest-PC -> host-code map
    |  - explicit block-exit metadata
    v
TranslatedMachOCarrierBuilder
    |
    v
ARM64 Mach-O dylib carrier
    |
    v
existing MOSAICSignNativeMachO
    |
    v
dyld / dlopen
    |
    v
TranslatedExecutionSession
    |
    v
DarwinX86Runtime
```

All executable AArch64 bytes are generated **before launch**. The mobile runtime never requests executable writable memory and never generates replacement blocks after execution begins.

Bundle preparation reuses Mosaic's canonical AOT source-stamp and metadata cache contracts. The translation artifact lives at:

```text
Contents/Resources/Mosaic/Translations/x86_64-darwin/main.aotx
```

A signed ARM64 carrier is then produced from that immutable artifact and passed through Mosaic's existing native Mach-O signing path. dyld maps its `__TEXT` executable pages; Mosaic does not perform an RW -> RX transition for translated guest code on iOS.

## AOT coverage model

Only guest PCs present in the precompiled block table may execute. An uncovered PC produces `AOTCoverageFailure` and execution stops deterministically. It is **not** a runtime translation request and there is no JIT fallback.

Coverage is expanded during preparation/compiler work through static discovery such as:

- `LC_MAIN`, exports, function starts and initializers;
- direct control-flow closure;
- relocations and fixups containing code pointers;
- Objective-C/runtime metadata with callable targets;
- conservative indirect-target sets where correctness can be established;
- translation of the private x86 dylib dependency graph.

Generated/self-modifying guest code cannot execute unless an equivalent target was representable and compiled before launch.

## Implemented instruction forms

The first decoder/emitter slice handles only forms whose semantics can currently be preserved without inventing an incomplete x86 flags model:

- `NOP`
- `MOV r64, imm64`
- `MOV r64, r64`
- RIP-relative `LEA`
- `PUSH r64`
- `POP r64`
- direct `JMP rel8/rel32`
- direct `CALL rel32`
- `RET`
- `SYSCALL` as an explicit ABI/runtime exit

Unsupported forms stop AOT compilation. In particular arithmetic and conditional instructions are not emitted until the RFLAGS strategy is implemented and tested.

## Execution ABI

Darwin x86-64 uses the Rosetta-style stable register assignment documented by public research:

```text
RAX..R15 -> X0..X15
RSP      -> X4
```

Mosaic reserves additional AArch64 registers in the translated-fragment ABI:

```text
X16  dynamic control-flow target
X17  guest-memory address scratch
X26/X27  invoker-owned state
X28  guest-address bias
```

Guest `RSP` never aliases host `SP`. Guest CALL/RET/PUSH/POP operate on guest memory. Host `RET X30` only returns a translated fragment to Mosaic's AOT executor.

The Darwin personality owns startup stack construction and future syscall/TLS/signal compatibility. The generic dispatcher/executor does not know Darwin. The Linux profile remains a first-class type but intentionally fails closed until its ABI personality is implemented.

## Reused Mosaic infrastructure

The experiment deliberately composes existing Mosaic mechanisms instead of creating a parallel emulator:

- `MachOLoader` / `MappedImage` for Intel Mach-O materialization;
- `AOTSourceStamp` / `AOTMetadata` for cache freshness;
- shared atomic-file publication;
- reusable `codegen::AArch64Encoder`;
- generic translated-block and PC-map contracts;
- `loader::MachODylibBuilder` for generated native carriers;
- the existing certificate, CMS/code-signature and `MOSAICSignNativeMachO` path;
- dyld/dlopen for executable mapping on iOS;
- runner-slot isolation for execution;
- compatibility layers remain the intended Darwin API backend.

Compiler/decoder/codegen and runner execution are intentionally separate concerns. The mobile host prepares the complete AOT product before launch; the runner should contain only the executor and guest personality necessary to consume the already-signed carrier.

## Next execution milestones

1. Finish the reusable executor-only runtime product and connect it to all isolated runner slots.
2. Route x86 bundles through translated carrier preparation while leaving the current native ARM64 path unchanged.
3. Implement Darwin x86-64 syscall/TLS/signal/commpage transitions through existing Mosaic compatibility infrastructure.
4. Add RFLAGS/lazy-flags semantics, integer ALU, conditional control flow and common x86 addressing modes.
5. Expand static AOT target discovery using Mach-O function starts, initializers, relocations/fixups and runtime metadata.
6. Translate private x86 dylibs into the same pre-launch artifact graph and connect the graph to Mosaic's dependency resolver.
7. Add SSE2/SSE4 -> NEON and later useful AVX lowering, always during AOT preparation.
8. Add an ELF/Linux personality reusing the same ISA frontend, artifact, carrier and executor contracts.
9. Benchmark cold AOT preparation separately from warm signed-carrier launch and optimize immutable cache reuse.

## Host tool

Build with:

```sh
cmake -S . -B build-x86 -DMOSAIC_BUILD_DBT=ON
cmake --build build-x86 --target mosaic-x86-aot mosaic_x86_translation_test
ctest --test-dir build-x86 -R x86_translation_contracts --output-on-failure
```

Compile an Intel Mach-O:

```sh
./build-x86/src/dbt/mosaic-x86-aot /path/to/IntelBinary /tmp/IntelBinary.aotx
```

The current artifact/compiler/runtime pieces are real, but x86-64 remains experimental and is not yet advertised as a generally supported launch architecture. Mosaic will only claim that once the signed-carrier runner path and required Darwin ABI coverage are validated end-to-end.
