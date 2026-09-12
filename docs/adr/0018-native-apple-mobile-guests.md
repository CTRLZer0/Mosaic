# ADR 0018 — Native Apple mobile guests

Status: Experimental

## Context

Mosaic was originally organized around macOS application bundles running on iOS/iPadOS through the compatibility and AOT preparation pipeline. That architecture already owns several expensive pieces of infrastructure that are useful beyond macOS compatibility:

- application import and persistent library metadata;
- ARM64 Mach-O inspection and signing;
- generation-bound runner slots;
- per-application VFS/AppData storage;
- crash capture, logging and resource supervision;
- the shared per-window IOSurface/Metal host compositor;
- the generation-bound Input Ring v3 transport;
- launch accounting and diagnostics.

Adding support for native iOS/iPadOS application bundles as a separate emulator/runtime would duplicate those systems and create two incompatible application lifecycles inside Mosaic.

## Decision

Mosaic treats a native iOS/iPadOS `.app` as another Apple guest kind and reuses the existing runtime infrastructure.

The shared `ApplicationBundle` parser is the authoritative bundle-layout classifier:

- `MacOSContents` uses `Contents/Info.plist` and `Contents/MacOS/<executable>`;
- `AppleMobileRoot` uses root `Info.plist` and `<bundle>/<executable>`.

The mobile host persists that distinction as guest metadata. `.ipa` files enter through the existing ZIP importer and are reduced to the contained `.app` before normal library handling continues.

### Execution

Native mobile guests do not synthesize a Mosaic AOT image. Their ARM64/ARM64e executable is transformed and signed for the leased runner slot, staged into the same generation-bound runner namespace and loaded with dyld.

The existing provider-kind ABI is retained for current UI consumers, but the planner exposes the concrete path as `Native iOS/iPadOS`, marks it preparation-ready, disables JIT and emits `nativeMobileRuntime=true`. Launch dispatch must use the parsed bundle kind rather than interpreting the legacy provider enum as proof that an AOT artifact exists.

Developer provider overrides do not replace the native-mobile path.

### Runner identity and application context

A native mobile guest executes inside an existing Mosaic runner slot. The slot identity and generation remain authoritative for transport and lifecycle ownership.

Before guest loading, the runner installs the staged guest bundle consistently at both Apple bundle layers:

- `NSBundle.mainBundle` resolves to the staged guest for Foundation callers;
- `CFBundleGetMainBundle()` resolves to a retained `CFBundle` for direct CoreFoundation callers and later-loaded guest frameworks.

The CoreFoundation override is supplied by the runner main image's existing dyld interpose mechanism. Before a native guest is installed it delegates to the real CoreFoundation function, so runner bootstrap code still observes the signed slot bundle. A slot process owns one authoritative generation and exits with that generation, so the installed bundle cannot cross application leases.

The guest process environment identifies:

- runner app group;
- slot and generation;
- guest executable and bundle paths;
- guest kind (`uikit`);
- the shared frame/input key.

### Persistent data

Native guest state is mapped onto Mosaic's existing per-application VFS `AppData/<entry-id>` root.

The runner binds the guest-visible `Documents` and `Library` locations to that persistent root and provides persistent `Library/Caches`, `Library/Preferences` and `tmp` directories. `HOME`, `CFFIXED_USER_HOME`, `TMPDIR` and `MOSAIC_GUEST_DATA_PATH` are set consistently with the same data root.

A new runner generation removes private links from the previous lease before installing the next application's bindings.

### Presentation and window lifecycle

Native UIKit windows do not use a second host UI protocol and do not enter Mosaic's legacy single-surface presentation path.

The per-window backend proven by MosaicQtQPA/FreeCAD is the shared guest-window compositor. `WindowSurfaceProtocol.h` freezes its v1 wire contract while intentionally retaining the historical marker for compatibility with existing Qt builds. Both Qt and UIKit producers publish the same 14-field record describing:

- a stable window identity for the current generation;
- an optional IOSurface backing store;
- logical frame and guest-screen geometry;
- z-order;
- visibility;
- alive/destroyed lifecycle state;
- the generation-bound input key.

For native guests every tracked `UIWindow` owns an independent double-buffered IOSurface pair. Visibility/key-window notifications update the top-level stack and a bounded display-link publisher refreshes visible backing stores. Destroyed windows emit an authoritative `alive=0` record so the host removes the corresponding Metal view.

The host compositor is guest-agnostic. The older `mosaic_presentQtWindowSurface…` selector remains only as a compatibility adapter into `mosaic_presentGuestWindowSurface…`; there is one record store, one geometry mapper and one Metal composition path. The legacy single-surface view is explicitly disabled whenever per-window records are active so it cannot compete with the authoritative window stack.

UIKit layer capture remains an adapter detail, not a new compositor. Frameworks that render outside normal UIKit layer capture may require later zero-copy/API-specific producers, but they must continue publishing through this same per-window contract.

### Input

The host uses the same generation-bound Input Ring v3 used by compatibility guests.

The native runner consumer:

- opens transport paths through verified directory file descriptors;
- uses `openat`, `O_DIRECTORY` and `O_NOFOLLOW` for guest-visible transport namespaces;
- validates the ring ABI before consuming records;
- uses the existing Darwin fast-input doorbell for event-driven wakeups;
- consumes bounded text sidecars from the same FIFO ordering domain.

Pointer coordinates stay in shared guest-screen space until the runner selects the frontmost visible `UIWindow`. Pointer capture keeps drags bound to their originating top-level, after which coordinates are converted to that window's local UIKit space. Keyboard input prefers the key window. This mirrors the screen-space routing model used by the Qt backend instead of collapsing all input into one synthetic surface.

UIKit adapters translate normalized Mosaic input into controls, scrolling, slider/switch changes, collection/table selection and `UIKeyInput` text delivery.

No second pointer/keyboard IPC protocol is introduced.

## Compatibility boundaries

This path does not imply that every App Store application can run unchanged.

Applications may still depend on capabilities Mosaic cannot reproduce inside a runner slot, including restricted entitlements, private services/frameworks, application extensions, background execution modes, protected keychain groups, system notification registration, StoreKit identity or other platform-managed state.

Those gaps must be surfaced as compatibility findings or declarative capabilities. They must not be hidden by weakening runner isolation or granting one application special access to another application's state.

## Security invariants

Native mobile support inherits the runner-slot isolation model rather than bypassing it.

The following remain required:

1. a launch request must validate against the leased slot and generation;
2. staged bundles must originate from the slot's allowed source root;
3. guest persistent data must resolve only to the application's Mosaic VFS entry;
4. runner transport names must be validated and traversal must reject symlink substitution;
5. executable paths must remain inside the inspected application bundle;
6. native guests must never reuse private process state from a previous runner generation;
7. window records and input must remain scoped by the generation-bound transport key.

## Validation

Core unit contracts cover both Apple bundle layouts and reject executable path escape. A second contract freezes the shared per-window surface ABI, including version, historical wire marker, field count, struct size and critical offsets.

The PR also carries an iPhoneOS-specific CI contract that syntax-checks the native UIKit bridge and runner process interposes, then builds one isolated runner slot without code signing. Physical-device testing remains required for lifecycle, per-window UIKit presentation, touch/keyboard latency, app-data persistence, slot recycling and applications using non-trivial system capabilities.

## Consequences

- Mosaic gains one Apple application model rather than two unrelated runtimes.
- Native iOS/iPadOS support immediately benefits from existing slot isolation, VFS, diagnostics, per-window compositor and input work.
- The window backend that supports complex Qt applications remains the one presentation authority for native mobile guests as well.
- macOS guest behavior and AOT artifact semantics remain unchanged.
- UI code must distinguish preparation readiness from literal AOT-artifact presence.
- future native-mobile compatibility work should extend shared Mosaic subsystems first and add guest-specific adapters only at the platform boundary.
