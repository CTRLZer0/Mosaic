# AOT-only execution contract

Mosaic's x86-64 compatibility path on iOS/iPadOS is strictly ahead-of-time (AOT).

## Non-negotiable runtime rules

- The runner never allocates writable-executable memory.
- The runner never translates x86 instructions after guest launch begins.
- There is no JIT fallback for an uncovered guest PC, indirect target, syscall path, generated-code page, or self-modifying-code path.
- Executable AArch64 bytes are produced before launch, packaged into an ARM64 Mach-O carrier, signed through Mosaic's existing signing pipeline, and mapped executable by dyld.
- Runtime code may dispatch only to blocks already present in the immutable AOT block table.
- Reaching a guest PC that has no compiled block is an **AOT coverage failure**. It is a compiler/discovery problem and fails closed.

## How coverage grows

Coverage is expanded before execution by improving static AOT discovery, for example:

1. `LC_MAIN`, function starts, exports and initializers;
2. direct control-flow closure;
3. relocation/fixup-derived code pointers;
4. Objective-C/runtime metadata that contains callable entry points;
5. conservative indirect-target sets where correctness can be established;
6. the complete private x86 dylib dependency graph.

If a target cannot be proven and compiled ahead of time, Mosaic does not execute it on iOS.

## Runtime boundary

The runtime owns only already-compiled execution state: guest registers, guest memory, PC lookup, block invocation, ABI transitions, stack/TLS/signals and compatibility bridges. It does not own code generation.

This keeps the x86 layer compatible with iOS executable-memory policy and makes the same AOT compiler/artifact pipeline reusable by future guest personalities such as Linux without introducing a second execution model.
