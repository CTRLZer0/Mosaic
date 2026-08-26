# ADR 0003: JIT enablement through a debugger-attach provider (MosaicJIT)

- **Status:** accepted
- **Date:** 2026-08-22
- **Reference:** `docs/MOSAIC_JIT_WHITEPAPER.md`

## Context

ADR 0002 concluded that the DBT path should prioritize AOT translation because `MAP_JIT` requires the *dynamic-codesigning* entitlement, which is not available through standard Apple Development certificates. The MosaicJIT whitepaper describes an alternative approach: enable JIT by attaching a debugger to the main Mosaic process from a separate extension (`MosaicJIT.appex`) embedded in the same application bundle, following the pattern demonstrated by StikJIT/StikDebug.

## Decision

1. Adopt the MosaicJIT architecture: **one installation, one user-facing application, and two processes when JIT is required**. The extension attaches `debugserver` to the Mosaic process, enables the required execution state, and then detaches.
2. The runtime depends only on the generic `ExecutionProvider` interface (`mosaic::exec`), with four planned backends:
   - `DebugJITProvider` — StikJIT/appex path, primary on supported stock devices;
   - `NativeJITProvider` — platform-provided JIT capability, when available;
   - `JailbreakJITProvider` — privileged backend, outside the initial scope;
   - `InterpreterProvider` — no-JIT fallback.
3. Accepted requirements: development or sideloaded builds with `get-task-allow = true`, valid pairing data, and a mounted Developer Disk Image for the debugserver flow.
4. Keep the extension deliberately minimal: target process information, pairing state, provider invocation, status reporting, and clean detach. It must not contain the Mach-O loader, AppKit compatibility layer, or guest runtime.
5. Integrate StikJIT as an XCFramework dependency under `third_party/StikJIT` (MPL-2.0), with provenance tracked in `docs/LICENSING.md`.

## Consequences

- **ADR 0002 is amended:** the execution strategy is no longer AOT-only. AOT remains an optimization and deployment path, but it is not a universal requirement. The loader still treats guest images as data; the `ExecutionProvider` decides how and where translated or prepared code is executed.
- Host code depends only on `mosaic::exec`; it contains no direct dependency on StikJIT.
- JIT activation should occur once per process whenever possible, with cached DDI, pairing, and provider state.
- Repository paths map to §14 of the whitepaper as follows: `Runtime/Execution/` → `src/exec/`; `MosaicJIT/Extension|IPC|Provider` → `src/mosaicjit/` (future appex target); `ThirdParty/StikJIT` → `third_party/StikJIT`.
