# ADR 0006: Dependency inspection and explicit AOT preparation

- **Status:** accepted
- **Date:** 2026-08-27

## Context

An application can be structurally valid while still depending on frameworks
that are absent from the host, embedded in the bundle, or implemented by
Mosaic. A single list of install names is not enough to explain a failed
launch or to build a reproducible preparation step.

## Decision

1. `DependencyInspector` classifies every linked install name into a stable
   diagnostic disposition: host-provided, native-forwarded, Mosaic-implemented,
   embedded, missing, unsupported, or preparation-required.
2. The inspector never copies proprietary system frameworks. It only resolves
   files already present inside the user-provided application bundle and emits
   a dependency map for the compatibility report.
3. `AOTExecutionProvider::prepareImage` is the explicit provider operation for
   building and validating a prepared image. The provider becomes prepared only
   after the serialized image passes its own validation.
4. RunSession metadata records the Mosaic version, host platform and runtime
   configuration in addition to application and execution identity.

## Consequences

- Application details can show a useful dependency map before launch.
- Missing dependencies become actionable diagnostics instead of opaque loader
  failures.
- Automatic AOT caching can later use the dependency records as part of its
  cache key without changing the analyzer API.
