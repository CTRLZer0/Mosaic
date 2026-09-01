# ADR 0004: Declarative compatibility profiles and execution planning

- **Status:** accepted
- **Date:** 2026-08-27

## Context

Application-specific behavior had started to leak into frontend and runtime
code. That makes adding the next macOS application progressively harder and
prevents the UI from explaining why a launch is experimental or needs
preparation.

## Decision

1. Application identity and compatibility quirks are represented by
   `mosaic::compatibility::CompatibilityProfile` records loaded from
   `db/compat/apps/*.profile` files.
2. `CompatibilityAnalyzer` owns bundle/Mach-O inspection and produces a
   structured report. It never selects a UIKit surface or mutates execution
   state.
3. Execution implementations expose descriptive metadata through
   `ExecutionProvider::kind/name/isPrepared`. `ProviderRegistry` is the single
   registration and diagnostics point.
4. `ExecutionPlanner` consumes analyzer state and provider snapshots. Auto mode
   prefers prepared AOT, then native execution, debug JIT, and interpreter;
   available-but-unprepared AOT is returned as a preparation step instead of
   silently downgrading.

## Consequences

- New application support can be shipped as data when existing providers are
  sufficient; runtime source does not gain an application-name branch.
- The mobile frontend can display a compatibility report and execution plan
  without knowing backend details.
- Profile parsing is intentionally small and line based for reviewability and
  future Compatibility Pack import/export.
- The planner is policy-only; provider lifecycle and AOT cache implementation
  remain separate follow-up work.
