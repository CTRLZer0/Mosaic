# ADR 0020 — Hosted system WebKit compatibility

Status: proposed

## Context

A large class of macOS applications does not ship a browser engine. It uses the
system WebKit framework directly, through `WKWebView`, through deprecated
WebKit1 `WebView`, or through wrappers such as Wry/Tauri and Qt WebView.

Reimplementing HTML, CSS, JavaScript, networking, media, accessibility or GPU
composition inside Mosaic would duplicate the browser already present on iOS,
create a second input/compositor path, and turn every WebKit release into a new
compatibility project.

A real iOS `WKWebView` also cannot live inside the AOT guest runner. The guest
expects the macOS Objective-C/AppKit object graph, while Mosaic's guest `NSView`
is a virtual desktop object rather than a UIKit view. Capturing a runner-local
WKWebView into a framebuffer would throw away native scrolling, text input,
accessibility and GPU composition.

## Decision

Mosaic treats the macOS WebKit API as a **hosted system service**.

1. The guest exports desktop-shaped WebKit Objective-C ABI objects.
2. Those objects contain compatibility state and callback ownership only; they
   never implement a browser engine.
3. Exactly one real iPadOS `WKWebView` is materialized in the mobile host for
   each live guest WebView identity.
4. DOM, JavaScript, CSS, URL loading, media, text input, accessibility, scrolling
   and WebKit compositing remain native iPadOS behavior.
5. Guest → host records reuse the authoritative runner-output parser and the
   `__MOSAIC_WEBVIEW__` JSON record family.
6. Host → guest callbacks reuse the generation-bound Mosaic input/control lane.
7. Large binary data crosses through slot/generation-scoped app-group sidecars,
   never through unbounded JSON/base64 output.
8. Tauri/Wry is a compatibility fixture and first consumer, not a special case.

## Mobile-host integration

PR #27 modularized `apps/mobile-host`; Hosted WebKit follows that layout:

- public bridge header: `apps/mobile-host/include/ui/guest/webkit/`;
- provider implementation: `apps/mobile-host/src/ui/guest/webkit/`;
- stdout parser: `apps/mobile-host/src/ui/guest/console/`;
- source registration: `apps/mobile-host/cmake/sources/UI.cmake`.

`MosaicGuestConsoleController+LiveConsole` remains the sole runner-output parser.
It recognizes a WebKit record and delegates it through the narrow
`MOSAICConsumeHostedWebViewRunnerLine` API. The WebKit provider is a separately
compiled translation unit, so TextKit/HUD changes do not compile or own the
browser provider.

## Presentation hierarchy and input ownership

Hosted WebKit does not mount a second fullscreen presentation path on
`MosaicGuestConsoleController.view`. A native WKWebView is reparented into the
same `guestCanvasView` that hosts WindowServer-backed guest surfaces.

The guest-side `WKWebView.frame` remains a macOS logical rectangle. The host
stores that logical rectangle separately and derives the UIKit frame by calling
the existing WindowServer presenter method
`mosaic_qtHostFrameForLogicalFrame:screenSize:`. Hosted WebKit must not carry a
second copy of the scaling/aspect-fit formula. Full-canvas WebViews derive their
frame directly from `guestCanvasView.bounds`.

WindowServer's layout pass remains authoritative for rotation, split-view and
host-size changes. Hosted WebKit chains onto `mosaic_layoutFromWindowServer`
rather than adding another `viewDidLayoutSubviews` owner.

Input ownership is intentionally asymmetric:

- a WebKit-only guest leaves native `WKWebView` interaction enabled, so UIKit and
  WebKit own touch, scrolling, keyboard, selection and accessibility directly;
- Hosted WebKit does not route those touches through `MosaicGuestInputView`;
- if a WindowServer-backed surface/input overlay is already authoritative, the
  WebKit provider does not disable or reorder it;
- Hosted WebKit does not invent a cross-family `zPosition` model when the guest
  has not supplied one.

This avoids duplicate input dispatch and keeps native WebKit behavior intact.
A future richer mixed-view model may expose explicit guest view/window ordering,
but it must extend the shared WindowServer/view hierarchy rather than add a
WebKit-specific compositor.

## Construction transaction

WebKit configuration has pre-init semantics. Mosaic therefore treats guest
construction as a transaction rather than creating the native view immediately.

The normal sequence is:

1. `create` allocates the guest identity and opens a pending host transaction;
2. scripts, handlers and other initializer-time records may be buffered;
3. `webViewConfiguration` carries reviewed serializable configuration metadata;
4. `webViewConstructionComplete` closes the guest initializer transaction;
5. the host creates/configures the native `WKWebView` and replays buffered state.

There is no timing delay and no global hook of the native system
`-[WKWebView initWithFrame:configuration:]`.

The configuration envelope currently preserves:

- default, non-persistent and identifier-backed `WKWebsiteDataStore` modes;
- JavaScript/content-JavaScript policy;
- media autoplay/user-action policy;
- app-bound-domain navigation mode;
- element fullscreen and reviewed WebKit preference keys;
- inline-media/background behavior;
- explicit `WKProcessPool` sharing.

A guest `WKProcessPool` is only an opaque UUID identity. The host maps
`inputKey + processPoolID` to one real native `WKProcessPool`, so two WebViews
sharing a pool in the macOS ABI share the corresponding native pool without
Mosaic simulating a browser process.

## Child windows

`WKUIDelegate` new-window creation is synchronous and WebKit supplies the target
`WKWebViewConfiguration`. Mosaic preserves this instead of replacing it with a
second creation path.

The host retains that exact native configuration behind a one-shot opaque token
and sends a bounded `webViewUICreateWindow` request to the guest. If the guest
delegate denies, times out, or the runner lease becomes stale, the host returns
`nil`. If it creates a child facade, the token is returned during that child's
normal construction transaction and the shared native materializer creates the
child from the original WebKit configuration.

The guest proxy inherits the opener's user-content controller, website data
store, process pool, preferences and custom-scheme metadata. Shared data-store
and cookie-store proxies keep multiple live WebView attachments and route via a
still-live identity rather than being pinned to a closed popup.

## WKFrameInfo snapshots

`WKFrameInfo` is treated as a transient WebKit snapshot, not as a durable Mosaic
frame object. Mosaic therefore does **not** derive frame identity from URL,
request, origin, DOM position or another heuristic.

When native WebKit supplies a `WKFrameInfo` through script-message, UI-delegate
or navigation-policy callbacks, the host:

1. assigns that exact Objective-C object an opaque UUID token;
2. retains the native snapshot inside the owning hosted WebView state;
3. sends the token plus request/main-frame/security-origin metadata to the guest;
4. creates a desktop-shaped `WKFrameInfo` proxy carrying only that token and
   observable metadata.

If guest code later passes that proxy to
`evaluateJavaScript:inFrame:inContentWorld:completionHandler:` or
`callAsyncJavaScript:arguments:inFrame:inContentWorld:completionHandler:`, the
host resolves the token back to the **same retained native `WKFrameInfo`** and
passes it back to native WebKit.

This preserves WebKit's own lifetime semantics. Mosaic does not claim that two
snapshots from separate delegate calls represent the same logical frame. If a
retained snapshot is no longer accepted after navigation, native WebKit remains
responsible for producing its normal invalid-frame error. If Mosaic has already
evicted the token, the operation fails closed before entering WebKit.

Retention is bounded to 256 snapshots per hosted WebView. The registry is also
cleared when the hosted WebView is destroyed or when its Web Content process
terminates. Tokens never cross WebView or runner-generation boundaries.

The same snapshot mechanism is used for classic and content-world script
messages, JavaScript dialogs/media-permission callbacks, and navigation-action
`sourceFrame`/`targetFrame` metadata. Navigation policy itself still has one
authoritative decision owner; the frame provider enriches the native delegate
surface rather than replacing the shared manager decision implementation.

## Implemented system-WebKit surface

The hosted provider currently includes:

- `WKWebViewConfiguration`, preferences, webpage preferences and process pools;
- default/non-persistent/identifier website data stores;
- `WKHTTPCookieStore`, observers, cookie policy and URL-filtered operations;
- `WKWebsiteDataRecord` fetch/removal;
- user scripts and script-message handlers;
- `WKContentWorld`, world-scoped handlers and reply-capable JavaScript IPC;
- `evaluateJavaScript`, content-world evaluation and `callAsyncJavaScript`;
- transient `WKFrameInfo` snapshots and native frame-targeted JavaScript;
- navigation lifecycle, policy, source/target frame metadata, state, title,
  progress and process termination;
- custom URL schemes and streaming task lifecycle;
- JavaScript dialogs and media-capture permission callbacks;
- custom upload panels while leaving native iOS file picking authoritative when
  no desktop override exists;
- synchronous child-window creation;
- navigation/download conversion and `WKDownloadDelegate` destination/failure
  lifecycle;
- lossless large download resume data through binary sidecars;
- HTTP authentication for serializable credential challenges;
- native trust/client-certificate default handling for opaque security material;
- native find-in-page;
- native content-rule compilation/storage;
- native PDF and web-archive generation;
- legacy WebKit1 `WebView`/`WebFrame` adaptation onto the same hosted WKWebView.

## Runner lease and sidecar rules

The host accepts WebKit state only for an input key that parses as a valid
runner slot+generation lease and resolves to that slot's app group.

A callback or binary sidecar from another generation must not be consumable by a
new guest reusing the same runner slot. Current sidecar families include custom
scheme bodies, cookie snapshots, generated artifacts, uploads, completed
downloads and large download resume data.

New provider code must not introduce a process-global app-group fallback.

## Rust / Objective-C compatibility rules

Wry/`objc2` exposes useful Cocoa edge cases that are treated as framework-level
contracts:

- Objective-C selectors and calling conventions must be exact;
- Block callbacks are retained only for their operation and complete at most
  once;
- guest WebView lookup uses weak values so Rust/Cocoa ownership controls lifetime;
- guest frame proxies resolve their WebView through that weak registry instead
  of retaining non-zeroing raw associated-object pointers;
- stale slot generations cannot complete callbacks in a later guest;
- bounded Cocoa waits may pump the existing Mosaic run loop/control lane;
- modern `NSApplication activate` is provided by the generic AppKit facade;
- unsupported semantics fail visibly rather than being fabricated.

No bundle identifier, application name or Tauri version is special-cased.

## Security boundaries

- Native WebKit exists only in the host process.
- The guest never receives a native WebKit object pointer.
- Configuration crossing the boundary is allowlisted; arbitrary KVC is not
  forwarded into the host.
- Host file access is limited to validated generation-scoped app-group staging
  paths.
- Server-trust and client-certificate objects stay native because serializing
  or fabricating `SecTrust`/identity objects would weaken the platform boundary.
- Frame tokens resolve only inside the exact hosted WebView state that retained
  the native snapshot.
- New-window and other synchronous decisions are bounded and generation-bound.

## Explicitly incomplete surfaces

The runtime deliberately remains fail-closed where exact semantics are not yet
available:

- snapshot APIs that require returning a real data-backed AppKit `NSImage`;
- some secondary/deprecated WebKit1 policy/resource delegate APIs;
- APIs whose native iOS WebKit counterpart is unavailable on the deployment
  target.

`NSImage` in the current AppKit facade is primarily an identity/optional-symbol
surface, so returning an empty image for a WebKit snapshot would be incorrect.
Snapshot forwarding should be enabled only after AppKit gains a reusable
bitmap/data-backed `NSImage` implementation.

## Validation

`tests/hosted_webkit_contract.py` locks the architectural invariants, including
mobile-host module placement, single native WebKit ownership, transactional
creation, process-pool sharing, child-window configuration adoption, shared data
stores, bounded binary transport, transient frame-snapshot semantics and single
navigation-policy ownership.

`tests/hosted_webkit_presentation_contract.py` additionally locks the shared
`guestCanvasView` placement, WindowServer-owned geometry mapping, shared layout
lifecycle and native WebKit input ownership.

`.github/workflows/hosted-webkit-contract.yml` runs the structural contracts and
syntax-checks both the composed guest facade and native provider against the
iPhoneOS SDK.

The merge gate also includes a physical-device smoke test:

```sh
scripts/test_hosted_webkit_device.sh
```

It builds and imports two ARM64 macOS fixtures: a direct Objective-C `WKWebView`
app and a current Wry app. Each fixture must complete a native WebKit
JavaScript/IPC round-trip, emit its durable readiness marker through the guest
run journal, and produce an on-device screenshot. A process that merely enters
its event loop is not accepted as Hosted WebKit readiness.

## Consequences

System-WebKit applications can reuse iPadOS WebKit quality and performance while
presenting the macOS ABI expected by the guest. Swift, Objective-C, C++, Rust,
Wry/Tauri, Qt WebView and legacy WebKit consumers converge on the same provider
instead of accumulating framework-specific rendering shims.

Chromium-family applications such as Electron, CEF and Qt WebEngine are a
separate runtime family. They must not be represented as if Chromium were
WKWebView; any future Chromium provider needs its own explicit architecture.
