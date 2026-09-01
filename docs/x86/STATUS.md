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
MachOCodeDiscovery
    |  - LC_MAIN / exports / resolver targets
    |  - LC_FUNCTION_STARTS
    |  - initializer pointers / offsets
    v
X86_64Decoder + X86AddressDecoder
    |  - object-format independent
    |  - 15-byte architectural bound
    |  - shared ModRM/SIB model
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
    |  - explicit direct/dynamic/conditional exits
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
executor-only MTR.framework
    |
    v
TranslatedExecutionSession -> DarwinX86Runtime
```

All executable AArch64 bytes are generated **before launch**. The mobile runtime never requests executable writable memory and never generates replacement blocks after execution begins.

Bundle preparation reuses Mosaic's canonical AOT source-stamp, metadata, validation and atomic-publication lifecycle. The translation artifact lives at:

```text
Contents/Resources/Mosaic/Translations/x86_64-darwin/main.aotx
```

A signed ARM64 carrier is then produced from that immutable artifact and passed through Mosaic's existing native Mach-O signing path. dyld maps its `__TEXT` executable pages; Mosaic does not perform an RW -> RX transition for translated guest code on iOS.

## AOT coverage model

Only guest PCs present in the precompiled block table may execute. An uncovered PC produces `AOTCoverageFailure` and execution stops deterministically. It is **not** a runtime translation request and there is no JIT fallback.

The compiler currently expands coverage before launch from:

- `LC_MAIN`;
- exported executable symbols and export resolver targets;
- `LC_FUNCTION_STARTS`;
- Mach-O initializer pointers and initializer offsets;
- direct branch/call/fallthrough closure;
- both statically known outcomes of conditional branches.

Indirect CALL/JMP/RET are executable only when the runtime-selected destination is already present in that immutable AOT PC map. The next coverage work is relocations/fixups containing callable pointers, Objective-C/runtime metadata, conservative indirect-target sets and the private x86 dylib dependency graph.

Generated/self-modifying guest code cannot execute unless an equivalent target was representable and compiled before launch.

## Implemented instruction/address forms

The current semantics-preserving slice includes:

- `NOP`;
- `MOV r64, imm64`;
- `MOV r64, r64`;
- `MOV r64, [mem64]` and `MOV [mem64], r64`;
- 64-bit `LEA` with generic ModRM/SIB addressing;
- `PUSH r64` / `POP r64`;
- direct `JMP rel8/rel32` and `CALL rel32`;
- indirect near `JMP r/m64` and `CALL r/m64`;
- `CMP r/m64,r64`, `CMP r64,r/m64`, and `CMP r/m64,imm8/imm32`;
- `TEST r/m64,r64`;
- short and near `Jcc` when the consumed flags are produced inside the same translated block;
- `RET`;
- `SYSCALL` as an explicit ABI/runtime exit.

The shared `X86AddressDecoder` handles base + index * {1,2,4,8} + signed displacement, RIP-relative addressing, displacement-only SIB forms, REX register extensions and the 64-bit ModRM/SIB special cases. Guest pointers stay in guest virtual-address form; the X28 address bias is applied only at memory dereference time.

### Local flag lowering

`CMP` is lowered through AArch64 `SUBS` and `TEST` through `ANDS`. A following Jcc in the **same translated fragment** consumes NZCV directly; taken and fallthrough guest PCs are materialized before the fragment returns and `CSEL` selects the next precompiled PC into X16.

This is deliberately not advertised as persistent RFLAGS support. A Jcc whose flags originate in an earlier translated block fails AOT compilation, and PF-dependent branches remain unsupported because AArch64 NZCV does not represent x86 parity. No approximate flag behavior is emitted.

## Execution ABI

Darwin x86-64 uses the Rosetta-style stable register assignment documented by public research:

```text
RAX..R15 -> X0..X15
RSP      -> X4
```

Mosaic reserves additional AArch64 registers in the translated-fragment ABI:

```text
X16  dynamic/conditional control-flow target
X17  guest-memory address scratch
X26/X27  invoker-owned state
X28  guest-address bias
```

Guest `RSP` never aliases host `SP`. Guest CALL/RET/PUSH/POP operate on guest memory. Indirect CALL preserves x86 pre-push RSP address semantics. Host `RET X30` only returns a translated fragment to Mosaic's AOT executor.

The Darwin personality owns startup stack construction and future syscall/TLS/signal compatibility. The generic dispatcher/executor does not know Darwin. The Linux profile remains a first-class type but intentionally fails closed until its ABI personality is implemented.

## Reused Mosaic infrastructure

The experiment deliberately composes existing Mosaic mechanisms instead of creating a parallel emulator:

- `MachOLoader` / `MappedImage` for Intel Mach-O materialization;
- reusable `MachOCodeDiscovery` in the loader rather than x86-specific Mach-O scanning;
- the canonical AOT source-stamp / metadata / atomic-publication lifecycle;
- reusable `codegen::AArch64Encoder`;
- generic translated-block and PC-map contracts;
- `loader::MachODylibBuilder` for generated native carriers;
- the existing certificate, CMS/code-signature and `MOSAICSignNativeMachO` path;
- dyld/dlopen for executable mapping on iOS;
- runner-slot isolation and one executor-only `MTR.framework` shared by all slots;
- compatibility layers remain the intended Darwin API backend.

Compiler/decoder/codegen and runner execution are intentionally separate concerns. The mobile host prepares the complete AOT product before launch; the runner contains only the executor and guest personality required to consume the already-signed carrier.

## Next execution milestones

1. Implement persistent/lazy x86 RFLAGS so flag dependencies can cross translated blocks, while keeping the current NZCV fast path for local producer/consumer pairs.
2. Add core integer ALU forms (`ADD/SUB/AND/OR/XOR`, shifts, INC/DEC and common immediate/group encodings) on top of the shared ModRM/SIB operand model.
3. Implement Darwin x86-64 syscall, TLS, signals/exceptions and commpage/CPU-feature surfaces through existing Mosaic compatibility infrastructure.
4. Expand pre-launch AOT discovery with relocations/chained or legacy fixups, Objective-C/runtime callable metadata and provably safe indirect target sets.
5. Translate private x86 dylibs into the same pre-launch artifact graph and connect it to Mosaic's dependency resolver.
6. Add SSE2/SSE4 -> NEON and later useful AVX lowering, always during AOT preparation.
7. Add robust multi-region guest address-space management for stack/heap/TLS/mmap.
8. Add an ELF/Linux personality reusing the same ISA frontend, addressing model, artifact, carrier and executor contracts.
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
