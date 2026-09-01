# Mosaic Legacy32 — Living Status

> Canonical implementation status for the experimental ARMv7/ARMv7s compatibility runtime.
>
> Update this file whenever a Legacy32 milestone changes state. A checked box means the
> implementation is wired into the production path and has a focused contract test unless
> the item explicitly says that physical-device validation is still pending.

Last structural update: 2026-09-01.

## Non-negotiable architecture rules

- [x] **AOT-only execution.** Guest ARM32 instructions are translated before launch.
- [x] **No runtime JIT fallback.** An indirect target that is absent from the immutable artifact fails closed.
- [x] **No guest-triggered writable+executable code pages.** Runtime execution may only enter pretranslated AArch64 blocks.
- [x] **Canonical block identity is `(guest PC, ARM/Thumb mode)`.** The historical Thumb low bit is normalized before lookup.
- [x] **Reuse Mosaic runtime infrastructure.** VFS, runner isolation, window/input backend and lifecycle remain shared with the native mobile runtime instead of becoming a parallel LiveContainer-style stack.

## Implemented and wired

### Mach-O and process bootstrap

- [x] Thin and FAT ARMv7/ARMv7s Mach-O inspection.
- [x] ARMv7 slice selection with bounds checks.
- [x] `LC_MAIN` / `LC_UNIXTHREAD` entry discovery.
- [x] Full ARM32 `LC_UNIXTHREAD` initial state preservation (`r0-r12`, SP, LR, PC, CPSR).
- [x] ARM/Thumb entry-mode normalization from CPSR.T / historical PC low bit.
- [x] Bounded 32-bit guest address space.
- [x] Guarded guest stack (`PROT_NONE | RW stack | PROT_NONE`).
- [x] Darwin32 commpage personality at the historical guest address.
- [x] Darwin initial stack builder for `argc`, `argv`, `envp` and `apple` vectors.

### AOT32 frontend / artifact

- [x] Immutable AOT32 artifact format with strict validation.
- [x] O(log n) exact translated-block lookup.
- [x] ARM/Thumb frontend and bounded basic-block decoder.
- [x] Initial Thumb-2 direct control-flow support.
- [x] Thumb ITSTATE tracking and fail-closed predicate validation.
- [x] Mosaic-owned normalized AOT32 IR.
- [x] AArch64 instruction encoder and block emitter.
- [x] Bounded graph discovery.
- [x] AOT32 graph linker with immutable direct-branch fixups.
- [x] Runtime exit contract for indirect branch/call, syscall and memory boundaries.
- [x] Shared entry trampoline / ARM32 state load-spill ABI.

### Static target discovery

- [x] `LC_FUNCTION_STARTS` decoding and AOT graph seeding.
- [x] `__mod_init_func` function-pointer seeding from materialized guest memory.
- [x] Static seed deduplication through canonical `(PC, mode)` graph identity.
- [x] Executable-range and instruction-mode validation for metadata-derived targets.

### Production preparation pipeline

- [x] `AOT32Compiler` orchestrates `ImageLoader -> target discovery -> graph build -> link -> validate`.
- [x] `AOT32Compiler::compileExecutableToFile` persists only a fully linked/validated artifact.
- [x] Entry instruction mode must be statically proven; ambiguous entry mode fails preparation.
- [x] End-to-end synthetic Mach-O contract covers inspector, thread state, function starts, graph, linker, serialization and artifact read-back.

### Darwin / Objective-C compatibility groundwork

- [x] Darwin32 syscall boundary and focused contracts.
- [x] Objective-C type-encoding parser.
- [x] Apple ARM32 call-layout planner.
- [x] Generation-local guest/host Objective-C proxy registry.
- [x] Signature-driven ARM32 Objective-C ABI catalog.
- [x] Native host Objective-C adapter groundwork.
- [x] Host-to-guest callback boundary restricted to already-translated AOT blocks.

## Wired but not yet considered production-complete

- [ ] **Objective-C bridge on a physical device.** Contracts exist, but real UIKit/Foundation message traffic, blocks, callbacks and exceptional signatures still need device validation.
- [ ] **Darwin process personality parity.** Commpage and initial stack are implemented; more observable iOS 10.x process state must be compared against real historical binaries.
- [ ] **AArch64 emitter coverage.** Core forms are implemented, but unsupported ARM/Thumb/VFP/NEON instructions still intentionally fail AOT preparation.
- [ ] **Runner integration.** The compiler/artifact path must be called by Mosaic mobile guest preparation and consumed by the generation-bound runner.
- [ ] **Shared window/input integration.** Legacy32 UIKit must ultimately publish through the same per-window backend used by native mobile guests and FreeCAD/Qt; do not create a second compositor.

## Remaining work — target completeness

These items are required before Mosaic can claim that arbitrary valid indirect branches have a high probability of resolving without a JIT.

- [ ] Apply classic dyld rebase opcodes before reading pointer-bearing metadata.
- [ ] Apply classic bind / weak-bind / lazy-bind metadata where required by the preparation model.
- [ ] Decode chained fixups for ARM32 images that contain them.
- [ ] Add exported-function targets as AOT seeds where the export kind denotes executable code.
- [ ] Parse Objective-C class/category/method metadata and seed every guest IMP.
- [ ] Parse Objective-C protocol/default implementation targets where executable pointers can escape indirectly.
- [ ] Seed C/C++ constructor tables beyond `__mod_init_func` where historical toolchains use alternate sections.
- [ ] Evaluate safe discovery of vtable/function-pointer targets without treating arbitrary data as executable code.
- [ ] Add explicit diagnostics listing which static source caused each seed and which unresolved indirect target failed at runtime.

## Remaining work — loader / dyld

- [ ] Load ARM32 dylib dependencies recursively with deterministic image identity.
- [ ] Implement `@rpath`, `@loader_path` and `@executable_path` resolution for Legacy32 dependencies.
- [ ] Build the historical dyld image-info view required by guest runtime queries.
- [ ] Support rebasing/sliding while keeping artifact block identities deterministic.
- [ ] Handle weak imports and reexports correctly.
- [ ] Implement TLS/thread-local sections and per-thread state.
- [ ] Model image initializers in dyld order, not merely as discoverable code targets.
- [ ] Add unload semantics only if a real supported application requires them; otherwise keep the generation immutable.

## Remaining work — CPU semantics

- [ ] Expand ARM integer/data-processing coverage.
- [ ] Expand Thumb-16 coverage.
- [ ] Expand Thumb-2 coverage.
- [ ] Implement multiply/divide variants used by target applications.
- [ ] Implement load/store addressing modes, including exclusive accesses.
- [ ] Implement barriers and atomic/exclusive-monitor semantics.
- [ ] Implement VFPv3 floating-point state and instructions.
- [ ] Implement required NEON instructions with explicit semantic tests.
- [ ] Preserve FPSCR and floating-point exception/control state.
- [ ] Validate unaligned-access behavior against the selected iOS/ARM personality.
- [ ] Add signal/exception delivery semantics needed by real applications.
- [ ] Support ARM EHABI / C++ unwind paths required by Objective-C++ and C++ applications.

## Remaining work — Darwin / iOS personality

- [ ] Expand Mach syscall coverage from real application traces instead of broad stub generation.
- [ ] Expand BSD syscall coverage from real application traces.
- [ ] Validate pthread/thread creation, TLS, locks and condition variables.
- [ ] Implement Mach ports/messages needed by UIKit/Foundation startup.
- [ ] Validate timebase, commpage time fields and monotonic/wall-clock behavior.
- [ ] Validate filesystem metadata, sandbox-visible paths and case behavior through Mosaic VFS.
- [ ] Model device/profile answers coherently as one historical iOS personality rather than independent hardcoded shims.
- [ ] Audit entropy/randomness APIs and stack-guard initialization.

## Remaining work — Objective-C / frameworks

- [ ] Seed every guest Objective-C IMP before launch.
- [ ] Validate `objc_msgSend` family variants and struct/floating return conventions used by ARM32 callers.
- [ ] Validate blocks and block-copy/dispose helpers across 32/64-bit ABI boundaries.
- [ ] Validate variadic Objective-C/C APIs or explicitly reject unsupported signatures.
- [ ] Add generation-safe host-to-guest callback lifetime enforcement.
- [ ] Verify UIKit application bootstrap through the shared Mosaic native-mobile runtime bridge.
- [ ] Route legacy windows through the shared per-window IOSurface protocol.
- [ ] Route input through the shared Mosaic input ring with the same guest-screen coordinate model.
- [ ] Add framework capability diagnostics tied to the selected legacy iOS version profile.

## Remaining work — artifact, cache and security

- [ ] Key artifacts by source Mach-O hash, selected slice, compiler version, ABI version and compatibility profile.
- [ ] Reject stale artifacts when any compiler/runtime contract changes.
- [ ] Make artifact persistence atomic (`temporary -> fsync -> rename`) before production use.
- [ ] Add an artifact manifest with seed-source statistics and unsupported-instruction diagnostics.
- [ ] Fuzz Mach-O32, ULEB128, dyld metadata and AOT32 artifact parsers.
- [ ] Add allocation/size caps to every newly introduced metadata table.
- [ ] Audit every runtime code path for accidental JIT/WX behavior.
- [ ] Verify all runtime indirect dispatches can only resolve immutable artifact blocks.
- [ ] Verify generation teardown invalidates Objective-C proxy/callback state.
- [ ] Verify malformed guest pointers never become unchecked host pointers.

## Remaining work — product integration / validation

- [ ] Detect ARM32-only iOS applications during normal Mosaic import/analysis.
- [ ] Surface Legacy32 preparation status and failure diagnostics in the existing app detail UI.
- [ ] Generate/cache the `.mo32` artifact during the existing preparation stage.
- [ ] Stage the artifact into the existing generation-bound runner slot.
- [ ] Start Legacy32 with Darwin commpage, guarded stack and initial thread state wired to the executor.
- [ ] Reuse the existing native-mobile VFS/data-container mapping.
- [ ] Reuse the existing native-mobile window/input backend.
- [ ] Validate clean termination and generation teardown.
- [ ] Validate at least one tiny synthetic ARM32 executable on device.
- [ ] Validate at least one historical UIKit ARM32 application on device.
- [ ] Build a regression corpus spanning ARMv7 and ARMv7s, Objective-C, C++, UIKit and OpenGL ES-era applications.
- [ ] Record launch traces and unsupported-instruction coverage instead of adding per-application hacks.

## CI / validation infrastructure

- [ ] GitHub Actions jobs must actually start and populate steps. Current infrastructure failures before `steps` exist are **not** compiler/test failures and are also **not** a passing result.
- [ ] Run all Legacy32 unit contracts on a clean macOS toolchain in CI.
- [ ] Add sanitizer builds for host-side parsers/tests where supported.
- [ ] Add deterministic artifact-generation tests (same input/config -> byte-identical `.mo32`).
- [ ] Add malformed/fuzz corpus regression tests.
- [ ] Add an on-device validation checklist to the PR before marking it ready for review.

## Definition of done for this experimental PR

Do **not** remove draft status until all of the following are true:

- [ ] The mobile preparation path invokes `AOT32Compiler` for ARM32 guests.
- [ ] The runner consumes a signed/staged immutable AOT32 artifact with no runtime translation fallback.
- [ ] Static target discovery includes function starts, initializers, exports and Objective-C IMPs after required rebasing/fixups.
- [ ] The minimum instruction subset required by the selected validation applications compiles without per-app decoder hacks.
- [ ] Darwin/Objective-C startup reaches UIKit through the shared Mosaic runtime/window/input backend.
- [ ] At least one real historical ARM32 UIKit app reaches a usable first window on a physical modern iOS/iPadOS device.
- [ ] W^X / no-JIT / generation-isolation invariants are re-audited after runner integration.
- [ ] CI is executing the tests rather than failing before job steps are scheduled.

## Development discipline

When checking a box:

1. link the implementation/contract in the PR development log;
2. state whether validation is unit, host integration, simulator, or physical device;
3. never promote an item from “wired” to “complete” solely because a type/API exists;
4. prefer architecture-level support over application-specific shims;
5. if a new workaround is application-specific, document why it cannot be expressed as a reusable ABI/runtime rule before merging it.
