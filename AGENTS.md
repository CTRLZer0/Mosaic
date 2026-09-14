# AGENTS.md — Mosaic Development Guide

This file defines the expected workflow for agents and contributors working on Mosaic compatibility, app support, and runtime integration.

## Core rule: Dependency Engine first

Do not develop app compatibility by repeatedly launching a guest, fixing one missing symbol, and trying again.

The Compatibility/Dependency Engine is the authoritative source for dependency routing and compatibility work. Runtime crashes are validation signals, not the primary discovery mechanism.

For every non-trivial guest compatibility task, use this flow:

1. Export the current runtime registry from `mosaic-compat`.
2. Audit the complete guest Mach-O closure against the iOS SDK and built Mosaic shims.
3. Group missing strong imports by provider/subsystem.
4. Generate every ABI-safe class/data export with `shimgen`.
5. Implement only functions whose ABI/semantics require typed code.
6. Rebuild the affected provider/facade.
7. Re-run the audit before launching the app.
8. Test the result on a real device and use the new runtime blocker only to validate or refine the engine.

A crash-by-crash workflow is acceptable only when the Dependency Engine reports the closure as covered but the real device proves otherwise. In that case, first fix the engine so it can predict the same issue next time.

## Standard commands

From the repository root:

```bash
build-host-tools/tools/mosaic-compat/mosaic-compat registry --json > /tmp/mosaic-registry.json

python3 third_party/MosaicToolchain/scripts/audit_guest_compatibility.py <guest-or-closure> \
  --shim-root ios/MosaicAOT/.build/sym/Debug-iphoneos \
  --registry /tmp/mosaic-registry.json \
  --output /tmp/mosaic-audit.json \
  --summary

python3 third_party/MosaicToolchain/tools/shimgen/shimgen.py \
  --diff /tmp/mosaic-audit.json \
  --out-dir /tmp/mosaic-generated-shims \
  --existing-source src/compatibility/shims/ios

# Optional on the development Mac: promote only SDK-certified NSString data
# imports whose exact runtime value can be observed safely in an isolated child.
python3 third_party/MosaicToolchain/tools/shimgen/shimgen.py \
  --diff /tmp/mosaic-audit.json \
  --out-dir /tmp/mosaic-generated-shims \
  --existing-source src/compatibility/shims/ios \
  --data-oracle build-host-tools/tools/mosaic-objc-oracle/mosaic-objc-oracle
```

Use the real closure whenever one exists. A closure audit is more valuable than auditing only the main executable because strong imports can originate many levels below the entry image.

The registry emitted by `mosaic-compat` is authoritative. Do not maintain a second provider-routing table in Python, shell scripts, Xcode project files, or individual shims.

## Provider and facade rules

Every compatibility component must resolve to one canonical runtime provider. Generated sources must be attached by provider identity, not by guest-specific project edits.

Prefer this implementation order:

1. Native iOS implementation with identical ABI and semantics.
2. Native iOS implementation through a Mosaic facade/re-export.
3. Apple-provided equivalent API adapted by a thin typed bridge.
4. Mosaic implementation with verified ABI and documented semantics.
5. Conservative compatibility fallback only when the guest can safely tolerate it.

Never guess a C/Swift function prototype merely to satisfy dyld. `shimgen` may automatically emit loader-safe Objective-C class/data exports, but functions and Swift entry points require ABI verification.

For `NativeAugmented` providers, preserve the native iOS re-export and add only the macOS delta. Do not copy an entire framework implementation when iOS already provides most of it.

When adding a provider, the build/packaging system must discover and attach `<runtimeProvider>.generated.m` automatically. Do not require a new source reference in `project.yml` or the Xcode project for every guest.

If the engine routes a symbol to provider `MU`, `MJ`, `MSUI`, etc., the final signed facade with that identity must physically export the symbol or re-export the library that does.

## Apple SDK/runtime reuse

Use Apple SDK `.tbd` files, public headers, toolchain runtimes, and binaries available on the development Mac as authoritative ABI/export references where license and platform rules permit their use during development.

Do not commit or redistribute proprietary Apple runtime binaries merely to satisfy a guest dependency. macOS dylibs are not automatically valid iOS runtime payloads even when they come from Xcode.

For shared Apple runtimes such as Swift:

- Compare the guest's imported symbols against macOS and iPhoneOS export sets.
- Re-export the Apple iOS runtime whenever it already provides the required symbol.
- Implement only the macOS-only delta in a Mosaic provider.
- Treat `libswift*` specially: never classify an import as native solely because its provider name starts with `lib`.
- Verify Swift symbols export-by-export against the actual iOS SDK/runtime.

For data constants that exist only on macOS, prefer the real documented/observed Apple value when it is stable and meaningful. A `NULL` data symbol is loader-safe but may still violate guest semantics. `shimgen --data-oracle` may promote a value automatically only when the macOS SDK AST classifies the import as data with exact `NSString *` ABI and the isolated `mosaic-objc-oracle resolve-data` child returns the `host-exact` contract. Never infer a constant value from its name. Oracle failure, timeout, type mismatch, or malformed output must fall back to `NULL` plus semantic review, not fail open.

## Test placement and regression policy

Every compatibility or runtime bug should become the cheapest deterministic test that can
reproduce it. Prefer unit tests for algorithms and state, contract tests for subsystem
boundaries, fixture/host E2E for multi-module behavior, and device E2E only for behavior
that genuinely depends on signing, extensions, UIKit/AppKit translation, or device runtime
semantics. Do not encode a host-reproducible bug only in the slow device harness.

CTest labels are part of the development interface. New tests should receive subsystem and
layer labels so focused commands such as `ctest -L compatibility` or `ctest -L loader` remain
useful. See `docs/testing-strategy.md`.

## Device testing and regressions

Real-device testing is mandatory for compatibility work because SDK export lists do not always match the runtime behavior of iPadOS/dyld.

Run guest tests sequentially. The mobile test harness can terminate the previous Mosaic instance before a new run, so parallel guest tests can produce false failures or missing log pointers.

Always distinguish these cases before changing compatibility code:

- Mosaic host freeze/crash before scene creation.
- Launch planner/preparation failure before `beginSession`.
- dyld missing-symbol failure in the guest.
- Guest runtime crash after the entry point was reached.
- UI/render/input failure after the guest is already running.

Use the run-scoped `Documents/Automation/<run-id>.logname` pointer when available instead of copying the entire log history.

Do not reboot a connected development device as part of routine debugging. Reboot only when explicitly necessary and make that action clear first. Prefer terminating the app, runner, debugger, or stale tooling state.

After a provider change, verify the symbol in the actual signed framework inside every affected runner, not only in an intermediate object file.

## Supporting a new or broken app

When adding or repairing app support:

1. Preserve the original guest and record bundle/version/build identifiers.
2. Build or recover the guest's real dependency closure.
3. Run the Dependency Engine before the first device launch when possible.
4. Prioritize strong missing imports; weak imports normally do not block dyld.
5. Solve gaps by subsystem/provider, not by individual crash order.
6. Reuse existing facades, workspaces, compatibility layers, and fast paths before writing new code.
7. Make new compatibility code reusable by future guests and expose it through the canonical provider.
8. Re-audit after every batch and record the numerical reduction in required missing symbols.
9. Launch on iPad and capture the first new blocker.
10. If runtime evidence contradicts the audit, improve the audit/registry so the discrepancy becomes detectable offline.

Do not hardcode compatibility behavior to Xcode, FreeCAD, MemDBG, or another named guest unless the behavior is genuinely application-specific and cannot be generalized.

## Working in a dirty repository

Mosaic is frequently developed in parallel. Before editing, inspect `git status` and keep changes scoped to the subsystem being worked on. Do not revert, reformat, or rewrite unrelated UI, localization, documentation, or runtime work simply because the tree is dirty.

Prefer focused diffs and reusable architectural fixes over broad cleanups during compatibility debugging.
