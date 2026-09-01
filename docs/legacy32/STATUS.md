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
- [x] **PR #36 remains full-AOT.** XEC/#35 is deliberately deferred until its performance characteristics are measured and validated; Legacy32 must not depend on XEC, Virtual JIT, runtime XIR execution or XEC translation caches in this experimental phase.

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
- [x] Classic dyld ARM32 rebase opcode engine with bounded ULEB parsing, operation caps and support for `POINTER`, `TEXT_ABSOLUTE32` and validated `TEXT_PCREL32` locations.
- [x] Main executable materialization runs classic rebasing before final segment protections and before pointer-bearing metadata scanning. The current main-image slide is zero by design.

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
- [x] Bounded ARM32 `LC_DYLD_EXPORTS_TRIE` / dyld-info export decoding.
- [x] Executable regular exports and resolver functions become AOT seeds; data/absolute/TLV/re-export entries do not.
- [x] `__mod_init_func` function-pointer seeding from materialized guest memory.
- [x] ObjC2 ARM32 `__objc_classlist` / `__objc_nlclslist` scanning.
- [x] ObjC2 ARM32 class + metaclass `class_ro_t -> baseMethods` IMP discovery.
- [x] ObjC2 ARM32 `__objc_catlist` / `__objc_nlcatlist` instance/class method IMP discovery.
- [x] Relative Objective-C method-list encodings fail closed instead of being guessed.
- [x] Static seed deduplication through canonical `(PC, mode)` graph identity.
- [x] Executable-range and instruction-mode validation for metadata-derived targets.

### Production preparation pipeline

- [x] `AOT32Compiler` orchestrates `ImageLoader -> metadata decode -> target discovery -> graph build -> link -> validate`.
- [x] `AOT32Compiler::compileExecutableToFile` persists only a fully linked/validated artifact.
- [x] Entry instruction mode must be statically proven; ambiguous entry mode fails preparation.
- [x] Compiler report records function-start, export, initializer and Objective-C IMP seed counts.
- [x] Compiler report records Objective-C class/category/method traversal statistics for future manifests/diagnostics.
- [x] End-to-end synthetic Mach-O contract covers inspector, thread state, function starts, export trie, graph, linker, serialization and artifact read-back.
- [x] Dedicated Objective-C metadata contract covers class, metaclass, category, duplicate IMP deduplication and fail-closed relative method lists.

### Darwin / Objective-C compatibility groundwork

- [x] Darwin32 syscall boundary and focused contracts.
- [x] Objective-C type-encoding parser.
- [x] Apple ARM32 call-layout planner.
- [x] Generation-local guest/host Objective-C proxy registry.
- [x] Signature-driven ARM32 Objective-C ABI catalog.
- [x] Native host Objective-C adapter groundwork.
- [x] Host-to-guest callback boundary restricted to already-translated AOT blocks.

## Implemented/tested infrastructure not yet wired into the production dependency loader

- [x] **Non-zero classic rebasing engine.** Dedicated contract applies a real non-zero slide and verifies pointer, text-absolute and PC-relative behavior. Production main-image loading still uses slide zero until recursive dylib placement exists.
- [x] **Classic bind parser/applicator.** Regular, weak and lazy bind streams are decoded with bounded ULEB/SLEB parsing, library-ordinal validation, addends and lazy `DONE` semantics.
- [x] **Bind resolver boundary.** Binding is decoupled from dependency policy through a resolver callback returning final guest runtime symbol addresses.
- [x] **Weak/special ordinal contracts.** Tests cover positive ordinals, `MAIN_EXECUTABLE` (`-1`), implicit weak lookup (`-3`) and weak imports.
- [ ] Wire the binder to the recursive image graph and actual export/weak/reexport lookup policy.
- [ ] Enable `TEXT_PCREL32` binding only after its ARMv7 behavior is validated against the selected real regression corpus; it currently fails closed.

## Wired but not yet considered production-complete

- [ ] **Objective-C bridge on a physical device.** Contracts exist, but real UIKit/Foundation message traffic, blocks, callbacks and exceptional signatures still need device validation.
- [ ] **Pointer-bearing metadata across slid dependency images.** Main-image rebase ordering is now correct, and the non-zero rebase engine is tested, but recursive dependency loading/binding/chained fixups are not yet wired. Arbitrary slid dependency metadata is therefore not yet claimed complete.
- [ ] **Darwin process personality parity.** Commpage and initial stack are implemented; more observable iOS 10.x process state must be compared against real historical binaries.
- [ ] **AArch64 emitter coverage.** Core forms are implemented, but unsupported ARM/Thumb/VFP/NEON instructions still intentionally fail AOT preparation.
- [ ] **Runner integration.** The compiler/artifact path must be called by Mosaic mobile guest preparation and consumed by the generation-bound runner.
- [ ] **Shared window/input integration.** Legacy32 UIKit must ultimately publish through the same per-window backend used by native mobile guests and FreeCAD/Qt; do not create a second compositor.

## Remaining work — target completeness

These items are required before Mosaic can claim that arbitrary valid indirect branches have a high probability of resolving without a JIT.

- [x] Implement classic dyld rebase opcode processing and order main-image rebasing before pointer-bearing metadata scanning.
- [ ] Apply non-zero classic rebasing to recursively loaded dependency images once their placement/slide is determined.
- [x] Implement classic regular / weak / lazy bind opcode parsing and a dependency-agnostic symbol resolver boundary.
- [ ] Apply classic bind / weak-bind / lazy-bind streams through the real dependency/export lookup graph.
- [ ] Decode chained fixups for ARM32 images that contain them.
- [x] Add executable export targets and resolver functions as AOT seeds.
- [x] Parse absolute ObjC2 class/metaclass/category method metadata and seed guest IMPs.
- [ ] Decode relative Objective-C method-list encodings if a supported ARM32 corpus actually contains them.
- [ ] Seed C/C++ constructor tables beyond `__mod_init_func` where historical toolchains use alternate sections.
- [ ] Evaluate safe discovery of C++ vtable/function-pointer targets without treating arbitrary data as executable code.
- [ ] Add explicit provenance for every seed (`entry`, CFG, function-start, export, initializer, ObjC IMP, future source) to compiler diagnostics/artifact manifest.
- [ ] Add unresolved-indirect-target diagnostics that report exact `(PC, mode)`, source block and available seed provenance.

## Remaining work — loader / dyld

- [ ] Load ARM32 dylib dependencies recursively with deterministic image identity.
- [ ] Implement `@rpath`, `@loader_path` and `@executable_path` resolution for Legacy32 dependencies.
- [ ] Build a dependency graph that understands positive ordinals, self/main/flat/weak lookup, weak imports and reexports.
- [ ] Apply the existing non-zero `Dyld32Rebaser` and `Dyld32Binder` while dependency segments are still writable.
- [ ] Build the historical dyld image-info view required by guest runtime queries.
- [ ] Support deterministic sliding while keeping artifact block identities stable per loaded image.
- [ ] Implement chained fixups where present.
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

- [x] Seed absolute ObjC2 guest IMPs declared by classes, metaclasses and categories before launch.
- [ ] Decode any relative ObjC method-list form proven necessary by the regression corpus.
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
- [ ] Fuzz Mach-O32, ULEB128, SLEB128, export-trie, ObjC metadata, dyld rebase/bind metadata and AOT32 artifact parsers.
- [x] Apply explicit entry/list/depth/count caps to the new function-start/export/initializer/ObjC metadata paths.
- [x] Apply explicit opcode-byte, symbol-name and operation-count caps to classic rebase/bind streams.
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
- [ ] Static target discovery includes function starts, initializers, exports and Objective-C IMPs **after required rebasing/fixups** for every loaded image.
- [ ] The minimum instruction subset required by the selected validation applications compiles without per-app decoder hacks.
- [ ] Darwin/Objective-C startup reaches UIKit through the shared Mosaic runtime/window/input backend.
- [ ] At least one real historical ARM32 UIKit app reaches a usable first window on a physical modern iOS/iPadOS device.
- [ ] W^X / no-JIT / generation-isolation invariants are re-audited after runner integration.
- [ ] CI is executing the tests rather than failing before job steps are scheduled.

## Development log

### 2026-09-01 — full-AOT policy reaffirmed + classic dyld substrate

- Reaffirmed that PR #36 remains fully AOT and does not consume XEC/#35 while XEC performance remains experimental/unmeasured for this use case.
- Added bounded classic ARM32 dyld rebase parsing/application.
- Wired main-image rebase validation/application before final protections and pointer-bearing metadata scanning.
- Added a non-zero-slide rebase contract covering pointer, text-absolute and PC-relative behavior.
- Added bounded classic regular/weak/lazy bind parsing with resolver abstraction.
- Added bind contracts for positive/special/weak ordinals, signed addends and multiple lazy records separated by `DONE`.
- Kept production bind application explicitly blocked on the recursive dependency/export resolution graph rather than introducing ad-hoc symbol shims.

### 2026-09-01 — target-discovery expansion

- Added bounded ARM32 export-trie decoding and executable export/resolver seeds.
- Added bounded ObjC2 metadata scanning for classes, metaclasses and categories.
- Added Objective-C IMP seeds to the production `AOT32Compiler` pipeline and compile report.
- Added a dedicated Objective-C metadata contract, including duplicate IMP canonicalization and fail-closed relative lists.
- Kept dependency-wide rebase/bind/fixup support explicitly open: pointer-bearing metadata is not considered globally complete until those transformations precede scanning for every loaded image.

### 2026-09-01 — static target completeness + Darwin bootstrap

- Added `LC_FUNCTION_STARTS` decoding and canonical ARM/Thumb seed generation.
- Extended graph discovery with immutable static seeds for indirect-call coverage.
- Added complete `LC_UNIXTHREAD` state decoding; CPSR.T is no longer guessed.
- Added Darwin32 commpage personality and guarded guest stack.
- Added Darwin dyld-style `argc/argv/envp/apple` initial stack builder.
- Added `__mod_init_func` target discovery from materialized guest memory.
- Added `AOT32Compiler` as the single end-to-end preparation orchestrator.
- Added focused and end-to-end contracts for the new boundaries.

## Development discipline

When checking a box:

1. link the implementation/contract in the PR development log;
2. state whether validation is unit, host integration, simulator, or physical device;
3. never promote an item from “wired” to “complete” solely because a type/API exists;
4. prefer architecture-level support over application-specific shims;
5. if a new workaround is application-specific, document why it cannot be expressed as a reusable ABI/runtime rule before merging it.
