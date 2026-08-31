# ADR 0019 — Hosted WebKit compatibility for Rust/Tauri guests

Status: proposed

## Context

Tauri desktop applications on macOS are not a second browser stack. Their Wry layer ultimately builds a `WKWebView`, configures WebKit custom URL schemes and user scripts, and connects the JavaScript side to Rust through WebKit script-message callbacks. Reimplementing HTML/CSS/JavaScript, networking, media or GPU composition in Mosaic would therefore duplicate work that already exists in iPadOS WebKit and would create a permanently divergent browser surface.

Mosaic also cannot simply instantiate the iOS `WKWebView` inside an AOT runner. The guest is compiled against the macOS Wry/AppKit object graph while Mosaic's guest `NSView` is a virtual desktop object, not a UIKit view. A runner-local `WKWebView` would render in the extension process and would then require an additional capture/copy/presentation path. That violates the native-first compatibility model and wastes both memory and GPU bandwidth.

## Decision

Mosaic treats desktop WebKit as a **hosted native provider**:

1. The guest receives a narrow desktop-shaped WebKit facade sufficient for Wry/Tauri contracts.
2. The facade never implements browser behavior. It serializes lifecycle/configuration commands onto the existing generation-bound Mosaic control path.
3. `MosaicGuestConsoleController+LiveConsole` remains the single parser for guest presentation markers. Hosted-WebKit messages are another presentation record handled by that parser rather than a new competing transport or swizzle.
4. The mobile host owns exactly one real iPadOS `WKWebView` for each guest WebView identity. WebKit continues to own DOM, JavaScript, CSS, media, URL loading, accessibility and GPU composition.
5. JavaScript message callbacks, navigation notifications and custom-scheme requests travel back to the guest over the existing bounded JSON control lane identified by the runner generation/input key.
6. Custom-scheme response bodies and large cookie snapshots use generation-scoped sidecar files instead of copying large assets through stdout/JSON. The control record contains only the relative sidecar identity and metadata.
7. `WKWebsiteDataStore` is also hosted. Cookie get/set/delete and browsing-data clearing execute against the data store of the native host WebView; the guest object is only an ABI/callback proxy.
8. Wry's default, non-persistent and identifier-backed data-store choices are forwarded as creation metadata and are applied to the native `WKWebViewConfiguration` before the host calls `initWithFrame:configuration:`. Mosaic does not rebuild a live WebView to change storage identity.
9. No Tauri application name, bundle identifier or version is special-cased. The boundary is framework-level and is reusable by Wry and other Rust applications that consume the same WebKit/AppKit contracts.

## Rust-specific compatibility rules

Tauri is the first consumer, but the bridge deliberately treats Rust/`objc2` behavior as a compatibility class rather than as an application hack:

- Objective-C class and selector ABIs exposed to Rust must be exact; a permissive `forwardInvocation:` fallback is not an acceptable substitute for typed Wry calls.
- Blocks supplied by Rust are retained only for the lifetime required by the matching asynchronous WebKit operation and are completed at most once.
- Script-message and custom-scheme delegate objects keep the same ownership semantics expected by `objc2`/Wry.
- The guest WebView registry uses weak values. Rust/Wry object ownership, rather than a Mosaic registry entry, controls when the facade dies; destruction also invalidates pending custom-scheme tasks.
- `didCommitNavigation`, navigation-response policy, back/forward state, page title updates and web-content-process termination are forwarded because Wry uses them for script injection, download policy and lifecycle callbacks.
- Modern `-[NSApplication activate]` reuses Mosaic's existing AppKit activation state rather than introducing a Tauri-specific application path.
- Wry synchronously waits for some Cocoa operations while pumping `NSRunLoop`. Mosaic services the existing generation-bound control plane during those bounded run-loop waits so asynchronous host callbacks can complete without a special cookie thread or second transport.
- A stale callback must be rejected when its WebView ID or runner generation no longer exists. It must never be delivered to a later guest reusing a slot.
- Rust panic/abort/process-exit behavior stays under the existing embedded-exit guard; Hosted WebKit does not add a second termination mechanism.
- Unsupported WebKit selectors fail visibly in diagnostics instead of being silently fabricated.

These rules form the initial `Rust ↔ Objective-C` edge-case policy for Mosaic and can later be reused by non-Tauri Rust frameworks.

## Transport contract

Guest → host messages are one-line JSON records prefixed with:

`__MOSAIC_WEBVIEW__`

Every record contains a protocol version, WebView ID, operation and generation-bound `inputKey`. The current operations include:

- `create`, `destroy`, `setFrame`, `setVisible`
- `addUserScript`, `addScriptMessageHandler`
- `navigate`, `loadHTML`, `evaluateJavaScript`
- `schemeResponse`, `schemeData`, `schemeFinish`, `schemeFailure`
- `navigationDecision`
- `cookieGetAll`, `cookieSet`, `cookieDelete`, `dataStoreClear`
- `dataStoreConfiguration`
- typed settings such as page zoom, user agent and inspectability

Host → guest events reuse `MOSAICSendGuestInputEvent` and therefore the existing generation-bound control channel:

- `webViewScriptMessage`
- `webViewSchemeRequest`, `webViewSchemeStop`
- `webViewNavigationPolicy`, `webViewNavigationResponsePolicy`, `webViewNavigationEvent`
- `webViewJavaScriptResult`
- `webViewState`, `webViewTitleChanged`, `webViewContentProcessTerminated`
- `webViewCookieResult`, `webViewCookieAck`, `webViewDataStoreAck`

The bridge protocol is intentionally independent of Tauri versions.

## Native data-store creation

Wry selects its `WKWebsiteDataStore` before creating the WebView. Mosaic preserves that ordering. The guest emits a `create` record followed immediately by a small `dataStoreConfiguration` record. The host temporarily buffers pre-create WebKit records for that WebView identity, applies the selected data-store mode to the native `WKWebViewConfiguration`, then materializes the single real WKWebView and replays the already-buffered user scripts/message handlers.

A short bounded fallback creates a default-store WebView for older compatible guests that do not emit data-store metadata. A late metadata record never causes Mosaic to destroy and recreate an already-live native WebView.

## Security and lifecycle

The `inputKey` is part of every hosted-WebView identity. Host state is discarded with the guest controller/session, and incoming events are rejected unless both WebView ID and generation key match. Sidecar paths are generated by Mosaic, contain no guest-provided path components, live below the runner application-group container, and are removed by the receiving side after consumption.

Arbitrary guest KVC is not forwarded into the host. Only explicitly reviewed WebKit keys required by the framework contract are allowlisted; for example Wry's `drawsBackground` setting is handled semantically while unrelated keys remain guest-local/unsupported.

Custom-scheme requests do not grant the host arbitrary access to guest files. The Rust/Wry handler remains the authority that produces a response; the host only transfers that response into native WebKit.

## Validation

`tests/hosted_webkit_contract.py` locks the architecture invariants: native WebKit may only be materialized in the mobile host, desktop WebKit continues to route through `MosaicAppKitCompat`, Rust lifetime/navigation contracts must remain present, cookie/data-store operations must stay host-backed, and data-store mode changes may not rebuild a live native WebView.

`.github/workflows/hosted-webkit-contract.yml` additionally syntax-checks the composed guest facade against the iPhoneOS SDK. This workflow intentionally uses the same dependency-free checkout pattern as Mosaic's existing CI.

## Consequences

- Tauri gets native iPad WebKit quality and performance with no browser engine port.
- Touch, keyboard, text input, accessibility, scrolling and WebKit compositing stay native rather than being translated through the desktop framebuffer input path.
- Cookie and browsing-data behavior is owned by the same native WebKit data store that performs URL loading; Mosaic does not maintain a competing persistent cookie database.
- Incognito and profile-backed Wry configurations preserve their native WebKit storage model.
- Mosaic gains a reusable Rust/Objective-C compatibility boundary that exposes real ownership, callback, run-loop and threading edge cases early.
- The compatibility surface remains smaller than the WebKit API. Features not exercised by Wry/Tauri should be added as typed semantic adapters only when a real framework contract requires them.
- A future direct in-process native provider can replace the transport without changing the guest-facing WebKit contract if Mosaic's runner isolation model changes.
