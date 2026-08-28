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
4. A released slot enters `NeedsSanitization`; the allocator will not hand it to another guest until the host wipes guest-owned persistent/staging state and explicitly marks the **same lease generation** sanitized. A delayed cleanup completion from an older generation is rejected.
5. Slot assignment is a launch-time operation. Normal guest file I/O stays native inside the slot's kernel-enforced sandbox, so there is no per-syscall performance tax.
6. `SandboxPolicy` and the MSys `dlopen`/`execve` fast path remain defense-in-depth controls and compatibility policy. They must not be described as the primary security boundary.
7. Strict sandboxing is enabled by default. A developer/compatibility setting may disable Mosaic's additional isolation policy for debugging, but the UI must make clear that this reduces guest isolation.
8. The host may belong to all runner slot app groups for staging/control. Each runner extension belongs only to its own slot group, so guest code cannot obtain another slot's group container through the process entitlements.
9. The number of concurrent isolated guests is intentionally bounded by the number of embedded slots. Increasing that limit is a packaging choice, not a runtime security compromise.
10. The host constructs one immutable `RunnerEnvironment` from the acquired lease before guest code runs. Slot index, generation, extension identifier, per-slot app group, guest roots and sandbox mode are therefore passed through one validated contract instead of being rediscovered from global defaults.
11. Frame/input/control IPC must migrate away from the legacy shared group `group.dev.mosaic.shared`. Strict runners consume `MOSAIC_RUNNER_APP_GROUP` from the generation-bound environment so compatibility surfaces cannot accidentally select a cross-guest writable namespace.

## Performance consequences

- No `realpath()` or policy daemon round-trip is required on normal guest I/O.
- Slot allocation is O(number of slots) and occurs only at launch/termination.
- Sanitization happens between guests and can be scheduled off the UI-critical launch path when a spare clean slot exists.
- Warm, already-sanitized slots can be kept ready, reducing time-to-first-instruction while preserving isolation.
- `RunnerEnvironment` is built once per launch. Compatibility hot paths consume precomputed strings/flags instead of reading settings databases or deriving container policy repeatedly.

## Migration

`RunnerSlotPool`, `SandboxPolicy` and `RunnerEnvironment` implement the lifecycle and handoff contracts independently from the current runner so they can land without interfering with active application-compatibility work.

The packaging integration must then:

1. generate multiple runner targets with distinct bundle IDs and slot app groups;
2. make the host a member of every slot group while each extension receives only its own;
3. acquire a generation-bound lease before staging guest state;
4. pass the resulting `RunnerEnvironment` into the runner launch;
5. update frame/input/OpenGL/Metal IPC to use `MOSAIC_RUNNER_APP_GROUP` rather than the global legacy group;
6. release the lease on every termination/failure path;
7. wipe the slot's guest-owned state and call `markSanitized(lease)` only after cleanup for that exact generation completes.

The active application-compatibility branch currently adds layer-backed frame streaming through the legacy global app group. When that work is synchronized into this branch, the frame path is explicitly part of step 5 and must be converted to the lease-specific app group rather than copied unchanged.
