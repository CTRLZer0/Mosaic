# Xcode 27 device validation — 2026-09-06

## Result

The updated host and four signed runners were installed on the connected iPad
Pro M4. Tests ran sequentially. MosaicHello passed the harness smoke test after
the shared ARM64 stack fix. Xcode entered its startup code but did not reach a
working UI: loading `libIDEApplicationLoader.dylib` failed with a missing
`_NSAppearanceNameControlStrip` import from IDEKit, expected in the
`MosaicAppKitCompat` facade. Xcode then aborted. This is a failed E2E attempt,
not a successful launch or a performance result.

Guest identity was read back from the iPad: `com.apple.dt.Xcode`, version 27.0,
build 25183.90.16, matching the recovered guest inventory. The macOS SDK on the
development Mac remains 26.2; the installed development Xcode was not substituted
for the guest. Device run IDs:

- MosaicHello: `20260906-133711-1-dev.mosaic.Hello` (smoke passed).
- Xcode: `20260906-133736-2-com.apple.dt.Xcode` (failed).

No guest UI screenshot was recovered. Run-scoped output and result JSON are
retained under `/tmp/mosaic-xcode-validation-20260906/device/`; the consolidated
Xcode output is `/tmp/mosaic-xcode-validation-20260906/xcode-run.log`.

## Shared fixes

The old ARM64 extended-assembly stack switch allowed compiler operands to use
x19, which also held the saved host stack pointer. The installed Debug binary
both reused it as the proposed new stack and overwrote it with the return value
before restoring SP. This explained the earlier return-path fault at address
0x50 and meant that an ordinary returning guest could fail after execution.

The trampoline now uses a naked function with explicit ABI argument registers,
preserves its callee-saved registers/frame, and leaves the return value in w0.
The unrelated debugger/JIT functions and x86 implementation were not changed.

`test_guest_stack.py` compiles and runs ordinary calls against the real stack
source at -O0 and -O2. It verifies argument/environment forwarding, a distinct
stack, repeated calls, positive/negative returns, and null-entry handling. It
is registered with CTest and runs at the start of mobile packaging, catching
this regression before an expensive build/install/device cycle. All four signed
packaged runner binaries were checked for the corrected trampoline.

The compatibility workflow also correlates runtime missing-symbol diagnostics
with the static audit. It preserves provider ambiguity and distinguishes
already-predicted strong gaps, claimed coverage needing investigation, and
images absent from the audit. Unknown ABIs remain unknown. The Xcode runtime
blocker correctly maps to existing AppKit work and is not an engine discrepancy.

## Complete inventory audit and reusable work queue

A fresh runtime registry was exported before testing. All 625 images enumerated
by the recovered planner map were present locally. Import/export analysis of
one license-agreement XPC service failed because it did not contain the selected
ARM64 architecture, so scan completeness remains false. Dynamic loads outside
the enumerated graph remain outside this completeness claim.

The audit reported 4,397 strong and 1,365 optional missing requirements. Isolated
shim generation produced 532 ABI-safe candidate exports and queued 3,486 typed
implementations for review. These are generation categories, not disjoint
counts of fully remediated symbols; semantic correctness remains separate.
Candidates were not applied to the shipping providers.

Largest provider work groups include unrouted CoreDevice (954), unrouted
CoreDeviceUtilities (569), and MosaicAppKitCompat (518). The failing appearance
symbol is explicitly classified as unknown because the current SDK provides no
authoritative declaration for it. Its type/value must not be guessed from its
name to silence dyld. Resolve this in the broader AppKit batch using authoritative
ABI evidence, then rebuild the canonical provider, inspect all signed facades,
and re-audit before another device validation.

Artifacts: `audit.json`, `provider-priorities.json`, `candidate-shims/`,
`runtime-evidence.json`, and `build.log` under
`/tmp/mosaic-xcode-validation-20260906/`.

Validation: ARM64 stack tests passed at both optimization levels, 17 workflow
and 38 audit tests passed, shell syntax and focused diff checks passed, and the
current iOS build/install succeeded. A successful smoke test does not establish
Xcode editor/render/input support.
