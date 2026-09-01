# ADR 0006: AOT-only product execution policy

- **Status:** accepted
- **Date:** 2026-08-28
- **Supersedes:** ADR 0003 for product execution

## Context

Mosaic previously explored multiple execution providers, including debugger-assisted
JIT, native executable-memory paths and an interpreter fallback. That flexibility
was useful while the loader and compatibility architecture were still being
validated, but it created product-level costs that no longer match the project:

- debugger/JIT setup adds pairing, DDI, entitlement and process-attach failure states;
- multiple providers make compatibility reports and user settings ambiguous;
- a silent fallback can change performance and semantics between launches;
- the mobile runtime already prepares signed/file-backed artifacts as its real
  deployment path;
- compatibility work benefits from one deterministic execution contract.

## Decision

1. **AOT is the only supported Mosaic product execution provider.**
2. Missing or invalid AOT preparation is a visible preparation/error state. The
   runtime must not silently fall back to JIT, native executable memory or an
   interpreter.
3. `ExecutionPlanner` may continue to parse legacy provider preferences from
   profile packs, diagnostics or older user defaults, but those values do not
   override the AOT-only policy.
4. Device JIT research is retained behind the explicit CMake option
   `MOSAIC_ENABLE_EXPERIMENTAL_JIT=ON`. The default is `OFF`.
5. With that option disabled, `src/mosaicjit` and `DebugJITProvider.cpp` are not
   part of the normal build and JIT-specific unit tests are not registered.
6. Host-native execution may remain in developer tools/tests where it is useful
   for validating loader, fixup and compatibility code on macOS. It is not a
   shipping mobile provider and must not appear as a product fallback.
7. Provider enum values and parsers are kept for compatibility with existing
   data formats until a deliberate schema migration removes them.

## Consequences

- Mobile execution has one deterministic lifecycle: **analyze → prepare AOT →
  validate → launch**.
- Product UI no longer needs JIT permission, pairing/DDI, interpreter fallback
  or forced-provider controls.
- AOT generation/validation failures cannot be hidden behind a different backend;
  they must be fixed at the source.
- Security and reliability improve because the standard build no longer includes
  debugger-assisted device JIT activation code.
- Experimental JIT work can still be reproduced intentionally without shaping
  the public architecture.
