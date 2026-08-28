# ADR 0009: Per-guest sandbox through isolated runner slots

- **Status:** accepted
- **Date:** 2026-08-28

## Context

A VFS policy or libc interposer is useful defense in depth, but it is not a sufficient security boundary for native macOS guest code. A guest sharing an iOS process can invoke native Apple APIs, inline system calls, or otherwise bypass a compatibility shim. If multiple guest applications also share one extension container, one application may inspect persistent files left by another application.

The project also has a strict performance requirement: filesystem isolation must not add expensive canonicalization, IPC or policy evaluation to every read/write syscall.

## Decision

1. The shipping strict sandbox uses **OS process/container isolation** as its primary security boundary.
2. Mosaic embeds a small fixed pool of equivalent AOT runner extensions. Every slot has a distinct extension bundle identifier and a distinct app-group/container identity, for example `MosaicAOT.Slot0` + `group.dev.mosaic.runner.slot0`.
3. One active guest owns exactly one slot. Two simultaneous guests never share a runner process or writable container identity.
4. A released slot enters `NeedsSanitization`; the allocator will not hand it to another guest until the host wipes guest-owned persistent/staging state and explicitly marks the slot sanitized.
5. Slot assignment is a launch-time operation. Normal guest file I/O stays native inside the slot's kernel-enforced sandbox, so there is no per-syscall performance tax.
6. `SandboxPolicy` and the MSys `dlopen`/`execve` fast path remain defense-in-depth controls and compatibility policy. They must not be described as the primary security boundary.
7. Strict sandboxing is enabled by default. A developer/compatibility setting may disable Mosaic's additional isolation policy for debugging, but the UI must make clear that this reduces guest isolation.
8. The host may belong to all runner slot app groups for staging/control. Each runner extension belongs only to its own slot group, so guest code cannot obtain another slot's group container through the process entitlements.
9. The number of concurrent isolated guests is intentionally bounded by the number of embedded slots. Increasing that limit is a packaging choice, not a runtime security compromise.

## Performance consequences

- No `realpath()` or policy daemon round-trip is required on normal guest I/O.
- Slot allocation is O(number of slots) and occurs only at launch/termination.
- Sanitization happens between guests and can be scheduled off the UI-critical launch path when a spare clean slot exists.
- Warm, already-sanitized slots can be kept ready, reducing time-to-first-instruction while preserving isolation.

## Migration

`RunnerSlotPool` implements the lifecycle contract independently from the current runner so it can land without interfering with active application-compatibility work. The follow-up packaging integration will generate multiple runner targets/entitlements and route each launch through the lease returned by the pool.
