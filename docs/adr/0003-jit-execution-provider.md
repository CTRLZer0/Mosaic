# ADR 0003: JIT enablement through a debugger-attach provider (MosaicJIT)

- **Status:** superseded by ADR 0006
- **Date:** 2026-08-22
- **Superseded:** 2026-08-28
- **Reference:** `docs/MOSAIC_JIT_WHITEPAPER.md`

## Context

ADR 0002 concluded that the DBT path should prioritize AOT translation because `MAP_JIT` requires the *dynamic-codesigning* entitlement, which is not available through standard Apple Development certificates. The MosaicJIT whitepaper described an alternative approach: enable JIT by attaching a debugger to the main Mosaic process from a separate extension (`MosaicJIT.appex`) embedded in the same application bundle, following the pattern demonstrated by StikJIT/StikDebug.

## Historical decision

1. Adopt the MosaicJIT architecture: **one installation, one user-facing application, and two processes when JIT is required**. The extension attaches `debugserver` to the Mosaic process, enables the required execution state, and then detaches.
2. Keep execution behind the generic `ExecutionProvider` interface, with JIT/native/interpreter variants.
3. Require development or sideloaded builds with `get-task-allow = true`, valid pairing data, and a mounted Developer Disk Image for the debugserver flow.
4. Keep the extension deliberately minimal and separate from the loader/AppKit runtime.

## Superseding decision

Mosaic subsequently pivoted to a complete **AOT-first, JIT-free product runtime**. The debugger-attach path is no longer part of the supported application architecture. See ADR 0006.

The implementation is retained only as an explicitly opt-in research path behind
`MOSAIC_ENABLE_EXPERIMENTAL_JIT=ON`. Normal builds do not compile the MosaicJIT
subsystem or the device `DebugJITProvider`, and product execution planning must
never fall back to JIT when an AOT artifact is unavailable.

## Historical consequences

The original JIT design remains useful as research documentation and as a record
of alternatives that were evaluated. It must not be interpreted as current
runtime guidance, a supported deployment path, or a requirement for the mobile
application.
