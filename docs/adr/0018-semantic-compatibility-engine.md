# ADR 0018: Semantic compatibility engine instead of generic stubs

- **Status:** accepted
- **Date:** 2026-08-30

## Context

Mosaic cannot become a general macOS compatibility runtime by treating every
missing symbol or Objective-C selector as a stub. ABI correctness only tells us
how arguments and return values move through the machine; it does not tell us
what state an API owns, which objects must remain alive, which callbacks must
fire, or which invariants the caller relies on.

The failure mode is particularly dangerous for Objective-C. A fabricated
`NSMethodSignature` followed by a zero/nil return can get an application past
`unrecognized selector`, while silently corrupting its state. The resulting
failure may surface much later as SIGSEGV, use-after-free, invalid collection
contents or an apparently unrelated renderer failure.

The same distinction exists for C functions. Finding a compatible calling
convention does not prove that a zero return, empty structure or ignored
callback is semantically valid.

## Decision

Mosaic will separate compatibility into four layers and will never promote ABI
knowledge to semantic support automatically.

### 1. ABI knowledge

The ABI catalog contains only facts required to marshal a call:

- Objective-C type encoding or C signature;
- argument and return layout;
- ownership annotations when known;
- structure and enum layout;
- source/provenance of the observation.

An `ABIOnly` contract is **not executable**. It exists so diagnostics, the Mac
Oracle and authoring tools can reason about the call safely.

### 2. Semantic contracts

A semantic contract is keyed by framework, target kind, class and member. It
describes one of these strategies:

- `NativeExact`: same host API exists and the ABI is compatible;
- `NativeRenamed`: host API has equivalent semantics but a different name;
- `Recipe`: behavior is expressed through verified semantic bytecode;
- `CustomBridge`: a built-in typed bridge is required for complex or hot APIs;
- `Unsupported`: Mosaic deliberately exposes the feature as unavailable.

A contract also records trust, origin, evidence count and deterministic layer
precedence. Only `HostExact`, `DifferentiallyVerified` or `BuiltIn` behavior is
eligible for execution. Merely observing a call repeatedly never makes it
executable.

### 3. Deterministic recipe VM

Most medium-complexity compatibility behavior should not require compiling a
new framework. Mosaic therefore uses a small, bounded recipe VM that can be
stored in the reserved `.mosaicpack` recipe section.

Initial operations cover:

- read receiver and arguments;
- typed constants;
- read/write per-object compatibility state;
- call a verified host selector or C function;
- enum translation;
- typed return;
- explicit compatibility fault.

Future operations may add object wrapping, collection transformation,
notifications/callbacks and structure adapters, but the instruction set must
remain bounded and verifiable.

The VM has no loops in v1, at most 256 instructions, a 32-value stack and at
most 16 arguments per host call. Execution uses fixed storage and performs no
heap allocation. This keeps malformed packs from becoming a guest-controlled
interpreter DoS and keeps the runtime path predictable.

Arbitrary downloaded native code is not a compatibility format.

### 4. Typed bridges for hot or complex APIs

Performance-sensitive or deeply stateful surfaces remain native C/Objective-C/
C++ implementations. Examples include windowing, OpenGL/Metal, input, process
semantics and high-frequency CoreFoundation paths.

The contract registry still describes those surfaces as `CustomBridge`, so the
learning and diagnostics layers see one coherent compatibility graph instead
of a parallel hard-coded universe.

## Runtime resolution pipeline

For every unresolved API Mosaic resolves in this order:

1. **Native exact forwarding** — same host class/member or symbol, verified ABI.
2. **Built-in typed bridge** — existing high-value implementation.
3. **Verified semantic recipe** — loaded and validated before guest entry.
4. **Explicit optional-feature disable** — only when a contract says the API is
   optional and the caller can observe unavailability safely.
5. **Structured compatibility fault** — record the missing semantic contract and
   stop the path cleanly.

There is no normal-path `return zero for unknown selector` stage.

The existing permissive/adaptive zero-return mechanisms are diagnostics only
and must be opt-in. `respondsToSelector:` must not advertise a member solely
because Mosaic knows its ABI.

## Stateful compatibility objects

Many desktop APIs are state machines rather than functions. Recipe execution
therefore gets a per-object state provider. State slots are typed and scoped to
the compatibility object/contract; they are not a global dictionary of magic
keys.

Typical examples:

- `setValues:forParameter:` stores a context parameter and `getValues:` returns
  that stored value;
- window/view relationships preserve identity and ownership;
- delegates and callbacks are retained according to the real API contract;
- system colors and singleton objects preserve process-lifetime identity where
  callers rely on stable pointers.

When state semantics become too complex or hot for the VM, the contract is
promoted to a typed bridge rather than growing ad-hoc recipe instructions.

## Intelligent learning pipeline

The intelligence lives on the cold path, not inside dispatch.

### Static analysis

Before launch Mosaic extracts:

- linked frameworks and symbols;
- Objective-C class/selector references;
- protocol references;
- known ABI encodings;
- likely framework ownership and availability on the iOS host.

This produces the initial compatibility graph and identifies calls eligible for
`NativeExact` forwarding without running the guest.

### Mac Oracle

A macOS companion runs the same application against real AppKit/Foundation and
captures selected API behavior. Tracing is targeted from the static graph; it
is not a blind `objc_msgSend` logger.

For each relevant call the Oracle normalizes:

- receiver class and selector/symbol;
- type encoding;
- arguments with pointer identities replaced by stable object IDs;
- return value/type;
- mutations to observed object state;
- emitted notifications/callbacks;
- ownership/lifetime observations;
- ordering relative to nearby compatibility calls.

### Differential verification

Mosaic replays or exercises the same contract on macOS and on the iOS bridge.
Results are compared using API-specific normalizers. Exact pointer values,
timestamps and platform-dependent cosmetic values are not compared literally.

A candidate recipe moves through:

`ABIOnly -> Observed -> DifferentiallyVerified`

Only the last state is automatically executable. Failed comparisons generate
new evidence; they do not relax the contract.

### Runtime evidence

Device crashes and compatibility faults are aligned with the call graph. A
later SIGSEGV is therefore associated with the last state-producing semantic
contract, not merely the final crash address. This is essential for detecting
cases where a bad nil/zero return poisoned state hundreds of calls earlier.

## Compatibility graph

The engine should maintain edges between contracts:

- requires;
- creates/returns;
- owns/retains;
- mutates;
- calls back;
- emits notification;
- aliases/forwards to host API.

This graph lets Mosaic rank fixes by reach instead of by raw crash count. A
correct implementation of one foundational contract such as `NSColor`,
`NSWindow`, `NSOpenGLContext` or pasteboard semantics may unblock dozens of
applications and should outrank an isolated application-specific selector.

## Hot-path requirements

Learning, graph building, signature discovery and differential analysis happen
before launch or off-device. At guest runtime:

- contract lookup is hash/table based;
- verified recipes are decoded before entry;
- VM execution uses fixed stack storage;
- native-exact forwarding should prefer Objective-C fast forwarding where
  possible;
- `NSInvocation` is reserved for calls that need argument/return adaptation;
- built-in typed bridges remain the fastest option for hot surfaces.

Apple documents `forwardingTargetForSelector:` as substantially cheaper than
full `forwardInvocation:` for simple redirection, so exact forwarding should
use the fast path and reserve `NSInvocation` for semantic manipulation.

## Support-pack evolution

`.mosaicpack` already reserves sections for selector tables, symbol tables,
recipe bytecode, resources and signatures. The next format pass will activate
those sections without changing the fixed header layout.

A pack will contain:

1. string pool;
2. semantic contract table;
3. selector/symbol token tables;
4. verified recipe bytecode;
5. enum/structure translation tables;
6. provenance/evidence metadata;
7. signature.

Unsigned or structurally invalid packs may be inspected by Studio but must not
be promoted to executable compatibility behavior by the mobile runtime.

## Migration plan

### Phase 0 — stop lying

- adaptive ABI fallback defaults off;
- ABI-only selectors are not reported by `respondsToSelector:`;
- unknown behavior produces a structured compatibility fault;
- legacy permissive fallback remains explicit diagnostics only.

### Phase 1 — semantic core

- `SemanticContractRegistry`;
- bounded `SemanticRecipeVM`;
- per-object typed state provider;
- Objective-C invocation adapter;
- contract fault telemetry.

### Phase 2 — native discovery

- pre-launch host API inventory;
- exact selector/symbol forwarding when name + ABI match;
- cache the resolved dispatch plan per guest fingerprint;
- never re-run discovery on the hot call path.

### Phase 3 — Mac Oracle + differential harness

- targeted trace plans from bundle analysis;
- normalized call/return/state traces;
- differential verification;
- candidate recipe generation with explicit trust transitions.

### Phase 4 — support packs as behavior

- activate selector/symbol/recipe sections;
- compile verified contracts into packs;
- signature/trust store;
- hot reload between guest sessions.

### Phase 5 — graph-driven refinement

- rank missing contracts by transitive application reach;
- correlate delayed crashes to prior semantic writes/returns;
- automatically propose reusable fixes;
- promote frequently executed recipes to typed bridges when profiling shows it
  is worthwhile.

## Immediate FreeCAD application

FreeCAD is a useful training workload but does not get application-specific
hacks. Current blockers should be modeled as generic contracts:

- `NSOpenGLContext` / `NSOpenGLPixelFormat`: stateful context and pixel-format
  contracts, not zero-return selectors;
- `NSColor`: stable object lifetime and color-space semantics;
- `NSView` / `NSWindow`: object identity, drawable ownership and notifications;
- Qt Cocoa capability probes: `respondsToSelector:` must reflect actual semantic
  support, not merely a known ABI.

Every fix should therefore improve the compatibility graph for other Cocoa/Qt
applications automatically.

## Consequences

- Missing APIs fail earlier and more honestly until contracts are implemented.
- Compatibility work becomes reusable behavior rather than a growing stub list.
- The desktop intelligence layer can learn aggressively without making device
  execution probabilistic.
- Support updates can evolve semantics without shipping arbitrary executable
  code.
- Complex APIs still require engineering; the engine does not pretend that API
  compatibility can be inferred safely from a method signature alone.
