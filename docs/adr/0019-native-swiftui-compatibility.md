# ADR 0019: Native SwiftUI compatibility for macOS guests

- **Status:** accepted
- **Date:** 2026-08-30

## Context

Mosaic already runs native Apple-platform code and is moving toward a semantic
compatibility model where host APIs are forwarded whenever their behavior is
actually compatible, translated when platform semantics differ, and
reimplemented only when the host does not provide the required behavior.

SwiftUI is a particularly strong fit for that model. iOS/iPadOS already ships
Swift, SwiftUI, CoreGraphics, QuartzCore, Metal, accessibility, text, image,
gesture and layout infrastructure. Reimplementing SwiftUI as a separate widget
toolkit would duplicate a large amount of native functionality, diverge from
Apple rendering behavior and create an unnecessary long-term maintenance
surface.

At the same time, forwarding the macOS SwiftUI framework blindly is unsafe.
SwiftUI binaries can depend on Swift metadata, protocol witness tables, generic
specializations, opaque result types, underscored framework symbols and
platform-specific scene/window semantics. A symbol existing on both platforms
does not by itself prove binary or semantic compatibility.

This ADR defines the full target architecture for running arm64 macOS SwiftUI
applications as native guests on iOS/iPadOS. Implementation may land in ordered
phases, but the architecture is not an MVP and must not introduce temporary
application-specific hacks.

## Decision

Mosaic will implement SwiftUI as a first-class compatibility provider built on
native host Swift/SwiftUI runtimes plus typed translation layers for macOS-only
behavior.

The core rule is:

> Forward what is ABI- and semantically compatible, translate what differs, and
> reimplement only what is missing.

The provider must live in the runtime/compatibility architecture rather than in
the Mosaic iOS frontend. Host UI code may present guest surfaces, but it must
not contain guest SwiftUI compatibility policy.

## Architecture

The SwiftUI provider is split into seven cooperating layers.

### 1. Swift runtime compatibility gate

Before guest entry, Mosaic inspects the Mach-O image and all embedded Swift
libraries to build a Swift compatibility profile containing:

- Swift ABI version and compatibility flags;
- imported `libswift*` dylibs;
- required Swift runtime symbols;
- protocol conformance and metadata accessor dependencies;
- Objective-C interoperability requirements;
- concurrency/runtime dependencies;
- SwiftUI symbol and framework dependency set;
- deployment target and SDK provenance when recoverable.

The execution planner classifies every dependency as one of:

- `NativeExact`;
- `NativeVersionGated`;
- `Translated`;
- `CustomBridge`;
- `Unsupported`.

A Swift runtime mismatch must fail during preparation with a structured
compatibility report rather than surfacing later as an arbitrary metadata or
witness-table crash.

Mosaic must never bundle or copy Apple system SwiftUI framework binaries from a
macOS installation. Compatibility is provided through host system frameworks,
Mosaic-owned bridges and metadata/symbol knowledge.

### 2. SwiftUI symbol router

The loader gets a dedicated Swift/SwiftUI-aware routing stage instead of
handling SwiftUI as a generic missing-symbol problem.

For each requested SwiftUI symbol the router records:

- mangled symbol name;
- demangled semantic identity when available;
- symbol kind (function, metadata accessor, witness table, nominal type,
  protocol descriptor, value witness, associated conformance, etc.);
- guest SDK/runtime provenance;
- host availability and compatibility evidence;
- selected provider strategy.

Exact host forwarding is allowed only for verified contracts. Underscored or
private SwiftUI symbols are version-gated and never assumed stable merely
because a name is present on the host.

Where the semantic identity is stable but the concrete symbol differs between
macOS and iOS, the router resolves through a typed bridge or generated mapping
instead of a string-based alias table.

### 3. Native SwiftUI graph execution

When compatible, guest SwiftUI view values, modifiers, environment propagation,
layout, drawing and animation execute through the native iOS/iPadOS SwiftUI
engine.

Mosaic does not introduce an intermediate virtual widget tree for ordinary
SwiftUI content. Preserving native graph execution is important for:

- layout fidelity;
- animation timing;
- text rendering;
- dynamic type;
- accessibility;
- focus and gesture behavior;
- Metal/CoreAnimation integration;
- energy efficiency;
- future host optimizations.

Translation should happen at platform boundaries, not between every SwiftUI
node.

### 4. App, Scene and lifecycle bridge

macOS SwiftUI applications commonly enter through the `App` protocol and build
one or more `Scene` values such as `WindowGroup`, `Window`, `Settings`,
`DocumentGroup`, menu-bar scenes or commands.

Mosaic introduces a guest scene coordinator that translates those semantics
into Mosaic `RunSession` and Window Server primitives.

Responsibilities include:

- discovering and invoking the guest SwiftUI application entry point;
- maintaining one guest application lifecycle independent of the Mosaic host UI;
- translating scene creation into Mosaic guest windows/surfaces;
- preserving stable scene and window identities;
- activating, deactivating and closing scenes;
- restoring scene state when supported;
- routing open-document/open-URL requests;
- exposing settings scenes through the guest application model;
- terminating the guest only when its application lifecycle requires it.

`WindowGroup` must create real Mosaic guest windows rather than flattening all
content into one host root view. Multiple windows therefore remain compatible
with the existing Mosaic Window Server and external-display architecture.

### 5. Platform semantic adapters

macOS-only SwiftUI behavior is implemented through typed adapters backed by
Mosaic subsystems. The initial complete surface categories are:

- window configuration, placement, resizing and minimum/maximum sizing;
- commands, command groups, keyboard shortcuts and menu integration;
- focus, hover, pointer and cursor semantics;
- drag and drop;
- clipboard/pasteboard;
- file importer/exporter and document flows;
- open panels/save panels through Mosaic dialog providers;
- settings and preferences scenes;
- toolbar/titlebar semantics;
- app activation and scene phase;
- desktop-style context menus;
- accessibility translation;
- notifications and open-URL routing;
- color/image/font/environment differences;
- AppKit-backed representables when a corresponding Mosaic compatibility
  provider exists.

Adapters use the semantic compatibility engine contracts introduced by ADR
0018. They are not generic zero-return shims.

If a feature cannot be represented correctly, the provider exposes it as
explicitly unsupported and emits a structured diagnostic. It must not advertise
support through `respondsToSelector:`, metadata routing or symbol resolution and
then silently return an inert object.

### 6. Hosting and window surfaces

Guest SwiftUI content is hosted by a dedicated runtime surface provider. The
provider owns the native hosting controller/view needed by the host OS, while
Mosaic owns guest window identity, geometry, focus, input routing and lifecycle.

The contract between SwiftUI and the Window Server is platform-neutral:

- create surface;
- attach/detach scene;
- update logical geometry;
- set visibility and activation;
- deliver pointer/keyboard/touch-derived guest input;
- report intrinsic/minimum sizing hints;
- invalidate and destroy.

The SwiftUI provider must not reach directly into Mosaic desktop-shell or phone
shell views. This keeps desktop, phone, external-display and future host shells
interchangeable.

### 7. Compatibility knowledge and differential validation

SwiftUI support is version-sensitive, so compatibility knowledge is data-driven.
The compatibility database records contracts keyed by at least:

- guest macOS version/SDK family;
- host iOS/iPadOS version family;
- Swift runtime compatibility tuple;
- SwiftUI semantic/symbol identity;
- provider strategy;
- evidence/provenance;
- verification status.

The Mac Oracle/differential harness should be able to capture equivalent SwiftUI
operations on macOS and Mosaic, comparing observable behavior such as:

- scene/window creation;
- layout geometry;
- environment values;
- command availability;
- focus transitions;
- callbacks and state changes;
- accessibility structure;
- rendering snapshots where deterministic comparison is useful.

Observed ABI information alone is never promoted automatically to executable
semantic support.

## Objective-C/AppKit interoperability

SwiftUI applications frequently cross into AppKit through representables,
application delegates, pasteboard, panels, NSView-backed controls and other
framework APIs.

SwiftUI compatibility therefore composes with existing framework providers. A
guest `NSViewRepresentable` or AppKit call is routed through Mosaic's AppKit
compatibility layer; SwiftUI does not maintain a private parallel AppKit shim.

This also means improvements made for native AppKit applications automatically
benefit mixed SwiftUI/AppKit applications.

## Concurrency and MainActor

SwiftUI assumes main-thread/MainActor semantics for significant parts of its
state and rendering lifecycle.

The runtime must preserve:

- guest main-thread identity;
- MainActor scheduling expectations;
- Swift concurrency runtime initialization;
- task-local and cancellation behavior where host-compatible;
- ordering between lifecycle callbacks and rendered state updates.

Mosaic must not solve SwiftUI scheduling issues by dispatching arbitrary calls
to the host main queue without preserving guest execution context.

## Diagnostics

SwiftUI failures require first-class diagnostics because raw mangled names are
not actionable.

A compatibility fault should include, when known:

- mangled and demangled symbol/member;
- framework and semantic category;
- guest SDK and Swift ABI information;
- host availability;
- selected/failed provider strategy;
- scene/window involved;
- nearest verified contract;
- whether failure occurred during preparation, metadata resolution, graph
  construction or runtime interaction.

The UI may present a human-readable version, but the immutable `RunSession`
diagnostic record remains the source of truth.

## Performance requirements

Native SwiftUI compatibility must not add a generic per-node interpretation
layer. Hot paths should resolve once and cache immutable routing decisions.

Required properties:

- symbol/metadata compatibility decisions cached per prepared image;
- no repeated demangling on render hot paths;
- no global lock around ordinary view updates;
- bounded bridge state owned by the relevant scene/object;
- native host SwiftUI rendering whenever verified compatible;
- compatibility instrumentation disabled or sampled outside diagnostic mode.

The expected steady-state overhead for fully native-forwarded SwiftUI view
operations should be close to the host SwiftUI path, with Mosaic overhead
concentrated at framework resolution, scene boundaries and translated desktop
semantics.

## Security and isolation

SwiftUI does not bypass Mosaic application isolation. Guest document access,
URL opening, pasteboard, drag/drop, file dialogs, networking and external
services continue through the same sandbox/policy providers used by non-SwiftUI
guests.

A native host framework call is not permission to expose host application state
or another guest's data.

## Implementation order

The architecture is complete from the start; these phases define implementation
order only.

1. Swift ABI/runtime inspection and compatibility profile.
2. SwiftUI-aware symbol/metadata router with native exact forwarding.
3. Guest `App`/`Scene` bootstrap and native hosted root surface.
4. `WindowGroup`/multi-window integration with Mosaic Window Server.
5. Environment, lifecycle and state propagation validation.
6. Commands, keyboard shortcuts, focus, pointer, clipboard and drag/drop.
7. Settings, documents, dialogs, toolbars/titlebars and remaining desktop
   semantic adapters.
8. AppKit-representable interoperability coverage.
9. Differential compatibility harness and versioned contract expansion.
10. Performance hardening, cache finalization and compatibility reporting.

Each phase must add reusable framework-level behavior. Application-specific
SwiftUI patches are rejected.

## Initial module boundaries

The implementation should converge on core-owned modules along these lines
(names may be adjusted to the repository's final module naming conventions):

- `SwiftRuntimeInspector` — guest Swift ABI/runtime dependency analysis;
- `SwiftUISymbolRouter` — typed SwiftUI symbol and metadata resolution;
- `SwiftUICompatibilityProvider` — provider registration and contracts;
- `SwiftUIGuestApplication` — guest App/Scene bootstrap and lifecycle;
- `SwiftUISceneCoordinator` — scene-to-Window-Server translation;
- `SwiftUIHostingSurface` — native host rendering surface adapter;
- `SwiftUIEnvironmentBridge` — platform/environment semantic translation;
- `SwiftUIDiagnostics` — structured Swift/SwiftUI failure records.

Core provider logic belongs under the shared runtime source tree. Platform glue
required specifically to host a native iOS/iPadOS SwiftUI surface may live under
Apple/iOS platform code, but policy and guest semantics must remain in the core
provider.

## Consequences

### Positive

- Mosaic reuses Apple's native SwiftUI renderer and runtime instead of cloning
  the framework.
- SwiftUI applications can share Window Server, sandbox, AppKit, input and
  compatibility infrastructure with existing guests.
- Support scales by semantic contracts and version profiles rather than by
  application-specific shims.
- Native-forwarded hot paths retain host performance characteristics.
- Failures become detectable during preparation and diagnosable in terms of
  Swift/SwiftUI semantics.

### Negative

- SwiftUI's underscored ABI surface requires strict OS/version gating.
- Compatibility may vary by guest SDK and host OS even when source-level APIs
  appear identical.
- Mixed SwiftUI/AppKit applications expose gaps in both compatibility layers and
  therefore require coordinated testing.
- Differential validation and metadata knowledge become long-term maintenance
  responsibilities.

## Rejected alternatives

### Reimplement SwiftUI as a Mosaic widget toolkit

Rejected because it duplicates a large native framework, loses fidelity and
creates permanent performance and maintenance costs.

### Blindly forward every matching SwiftUI symbol

Rejected because matching symbol names do not guarantee Swift metadata, generic
ABI or semantic compatibility.

### Translate SwiftUI into UIKit/AppKit widgets node by node

Rejected because it inserts an unnecessary virtual UI layer into every render
path and would diverge from native SwiftUI behavior.

### Add per-application SwiftUI fixes

Rejected because Mosaic's goal is framework-level compatibility. Compatibility
must be reusable, versioned and evidence-backed.
