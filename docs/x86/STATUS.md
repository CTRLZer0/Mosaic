# x86-64 translation status

The x86-64 layer is an **experimental, fail-closed AOT backend**. Its first personality targets Intel macOS Mach-O applications and AArch64 hosts; the architecture intentionally keeps Linux/ELF policy outside the instruction translator.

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
    |  - x86 guest image payload
    |  - sorted x86-PC -> host-code map
    |  - explicit block-exit metadata
    v
future dispatcher / runtime ABI bridge
```

Bundle preparation uses the existing Mosaic AOT cache contracts (`AOTSourceStamp`, `AOTMetadata`, atomic metadata publication). Translated artifacts live separately under:

```text
Contents/Resources/Mosaic/Translations/x86_64-darwin/main.aotx
```

Native AOT v2 is deliberately not overloaded. Native AOT assumes executable bytes retain the guest image layout and can be mapped directly at the image base. Cross-ISA translation needs two address spaces: original x86 virtual PCs and AArch64 code offsets. `.aotx` makes that mapping explicit while keeping its code region page-aligned for the existing `ExecutableMemory::allocateFromFile()` fast path.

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
- `SYSCALL` as an explicit runtime exit

Unsupported forms stop compilation. This is intentional. In particular arithmetic/conditional instructions are not emitted until the RFLAGS strategy is implemented and tested.

## ABI model

Darwin x86-64 currently uses a Rosetta-style stable register context:

```text
RAX..R15 -> X0..X15
RSP      -> X4
```

Guest `RSP` never aliases host `SP`. `CALL` pushes a guest return PC onto guest memory; guest `RET` pops its target into dispatcher scratch register `X16`. The host `RET X30` at the end of each fragment only returns control to Mosaic's dispatcher.

The Linux profile exists as a first-class type (`ELF64` + `LinuxX86_64`) but intentionally returns `Unsupported` for its runtime register assignment. Linux support should add a personality, not fork the x86 decoder/compiler.

## What is reused

This experiment deliberately hooks into existing Mosaic paths rather than creating a parallel emulator:

- `MachOLoader` and `MappedImage` for Intel Mach-O inspection/materialization;
- `AOTSourceStamp` / `AOTMetadata` for cache invalidation;
- atomic AOT publication conventions;
- the dependency-free AArch64 encoder approach already validated by Mosaic AOT32 work;
- the existing `src/dbt` module/feature flag;
- the file-backed executable-memory design (`allocateFromFile`) for the upcoming dispatcher;
- existing runtime/dyld/compatibility layers remain the intended Darwin personality backend.

## Next execution milestones

1. Add the dispatcher that binary-searches the immutable PC map and invokes AArch64 fragments without writable-executable memory.
2. Implement Darwin x86-64 process/ABI transitions: syscall boundary, signals/exceptions, TLS, commpage/CPU-feature surface and x86 ABI calls into Mosaic compatibility symbols.
3. Add RFLAGS/lazy-flags semantics, conditional control flow, integer ALU and common memory addressing modes.
4. Feed Mach-O function starts, initializers and indirect-target discoveries into AOT seed discovery.
5. Translate private x86 dylibs into the same artifact graph and connect them to the existing dependency/fixup resolver.
6. Add SSE2/SSE4 -> NEON and later AVX lowering where useful.
7. Add an ELF/Linux personality reusing the same ISA frontend and artifact format.
8. After dispatcher correctness, connect the `.aotx` code mapping to `ExecutableMemory::allocateFromFile()`/immutable RX execution and benchmark launch/cache behavior.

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

The current artifact is a translation product, not yet a promise that an arbitrary Intel application will launch. Execution remains gated until the dispatcher and Darwin ABI bridge are complete.
