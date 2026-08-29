# ADR 0009: Per-guest sandbox through isolated runner slots

- **Status:** accepted / implemented on mobile AOT path
- **Date:** 2026-08-28
- **Updated:** 2026-08-29

## Context

A VFS policy or libc interposer is useful defense in depth, but it is not a sufficient security boundary for native macOS guest code. A guest sharing an iOS process can invoke native Apple APIs, inline system calls, or otherwise bypass a compatibility shim. If multiple guest applications also share one extension container, one application may inspect persistent files left by another application.

The project also has a strict performance requirement: filesystem isolation must not add expensive canonicalization, IPC or policy evaluation to every read/write syscall.

## Decision

1. The shipping strict sandbox uses **OS process/container isolation** as its primary security boundary.
2. Mosaic embeds a fixed pool of four equivalent AOT runner extensions. Every slot has a distinct extension bundle identifier and a distinct app-group/container identity: `dev.mosaic.Mobile.MosaicAOT.SlotN` + `group.dev.mosaic.runner.slotN`.
3. One active guest owns exactly one slot. Two simultaneous guests never share a runner process or writable container identity.
4. A released slot enters `NeedsSanitization`; the allocator will not hand it to another guest until the host wipes guest-owned persistent/staging state and explicitly marks the **same lease generation** sanitized. A delayed cleanup completion from an older generation is rejected.
5. **Ambiguous termination is never treated as cleanup authority.** If the host loses heartbeat/supervision or a request times out after it may have started, the lease is released only into `NeedsSanitization` and remains quarantined. Mosaic does not wipe or reuse that slot because PlugInKit may still have a live process in the same sandbox identity.
6. Slot assignment is a launch-time operation. Normal guest file I/O stays native inside the slot's kernel-enforced sandbox, so there is no per-syscall performance tax.
7. `SandboxPolicy` and the MSys `dlopen`/`execve` fast path remain defense-in-depth controls and compatibility policy. They must not be described as the primary security boundary.
8. Strict sandboxing is enabled by default. A developer/compatibility setting may disable Mosaic's additional compatibility policy for debugging, but it must never merge two active untrusted guests into one runner process.
9. The host belongs to all four runner slot app groups for staging/control. Each runner extension belongs only to its own slot group, so guest code cannot obtain another slot's group container through the process entitlements.
10. The number of concurrent isolated guests is intentionally bounded by the number of embedded slots. Increasing that limit is a packaging choice, not a runtime security compromise.
11. The host constructs a generation-bound transport identity before guest code runs. Slot index, generation, extension identifier, app group and the `sN-gGEN-<uuid>` request/input key are validated as one contract rather than rediscovered from global defaults.
12. The signed runner derives its immutable slot from `Bundle.main.bundleIdentifier` and treats host request fields as claims that must match that identity. A request for Slot1 cannot be accepted by Slot2 even if it reaches the wrong extension context.
13. Guest-controlled environment variables cannot override transport identity. The runner applies optional guest environment first, then rewrites `MOSAIC_RUNNER_APP_GROUP`, slot, generation, guest paths and frame key from trusted lease state.
14. Frame, OpenGL raster, Core Animation layer, menu, mmap input, text sidecars and JSON fallback/control transport all use the lease-specific app group. The release host no longer carries `group.dev.mosaic.shared` in its entitlements.
15. After a terminal response is published, the runner forces process teardown so the next generation starts with a fresh heap, dyld namespace, Objective-C registry and compatibility global state. The runner also wipes its private `Documents/MosaicRunner` generation root before accepting a new generation.

## Packaging contract

`ios/MosaicAOT/project.yml` defines four real Xcode app-extension targets through a shared target template:

- `MosaicAOTSlot0` → `dev.mosaic.Mobile.MosaicAOT.Slot0` → `group.dev.mosaic.runner.slot0`
- `MosaicAOTSlot1` → `dev.mosaic.Mobile.MosaicAOT.Slot1` → `group.dev.mosaic.runner.slot1`
- `MosaicAOTSlot2` → `dev.mosaic.Mobile.MosaicAOT.Slot2` → `group.dev.mosaic.runner.slot2`
- `MosaicAOTSlot3` → `dev.mosaic.Mobile.MosaicAOT.Slot3` → `group.dev.mosaic.runner.slot3`

The build/package script treats this as all-or-nothing. It requires all four products, adds the compatibility re-export frameworks to each runner, signs all embedded frameworks, signs each appex with its own entitlement file/profile, verifies the products and only then signs the outer host app. The old single `MosaicAOT.appex` and its shared entitlement file are not part of the release package.

`MosaicDesktopGuestLaunchCoordinator.supportsConcurrentIsolatedGuests` is not a hard-coded feature flag. It becomes true only when the installed host can resolve all four expected extension bundle identifiers and all four slot app-group containers. Development or incomplete packages therefore fail closed to one guest.

`scripts/verify_runner_slot_contract.py` is a platform-neutral regression check for this layout and transport wiring. CI runs it without requiring Apple provisioning or a device.

## Performance consequences

- No `realpath()` or policy daemon round-trip is required on normal guest I/O.
- Slot allocation is O(number of slots) and occurs only at launch/termination.
- Sanitization happens between guests; when spare clean slots exist it does not need to block another application's launch.
- Input hot paths use a bounded mmap SPSC ring in the slot app group. JSON remains a degraded/control fallback rather than the normal pointer/scroll path.
- Bundle staging is cached inside the acquired slot and APFS copying/cloning is used where available; a slot change never reuses another slot's signed guest cache.
- AOT/signature cache names are slot-specific because the guest CodeDirectory entitlement identity must match the runner extension that loads it.

## Lifecycle summary

1. Acquire a clean generation-bound lease.
2. Select the lease-specific extension ID and app group.
3. Sign/cache the guest for that runner identity and stage the bundle inside the slot group.
4. Create a `sN-gGEN-<uuid>` request key and send slot + generation claims to the extension.
5. Runner validates those claims against its signed bundle identity before touching guest state.
6. Guest runs with slot-specific input/frame/menu/control transport.
7. On authoritative terminal response: runner exits, host wipes the slot group, then `markSanitized(lease)` makes that exact generation reusable.
8. On ambiguous timeout/supervision loss: host quarantines the lease in `NeedsSanitization`; no wipe and no reuse occurs.

This model intentionally prefers temporary capacity loss over a race that could place two untrusted applications in the same OS sandbox identity.
