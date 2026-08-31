# ADR 0019 — Hosted WebKit compatibility for Rust/Tauri guests

Status: proposed

## Context

Tauri desktop applications on macOS are not a second browser stack. Wry ultimately builds a `WKWebView`, configures WebKit custom URL schemes and user scripts, and connects JavaScript to Rust through WebKit callbacks. Reimplementing HTML/CSS/JavaScript, networking, media or GPU composition in Mosaic would duplicate iPadOS WebKit and create a permanently divergent browser surface.

Mosaic also cannot simply instantiate an iOS `WKWebView` inside an AOT runner. The guest expects the macOS Wry/AppKit object graph while Mosaic's guest `NSView` is a virtual desktop object, not a UIKit view. A runner-local browser would require another capture/copy/presentation path and would waste memory and GPU bandwidth.

`main` now also treats runner transport identities as strict leases: valid keys encode slot and generation, and legacy shared app-group fallbacks are rejected. Hosted WebKit follows the same rule rather than inventing a second lifetime namespace.

## Decision

Mosaic treats desktop WebKit as a **hosted native provider**:

1. The guest receives a narrow desktop-shaped WebKit facade sufficient for Wry/Tauri contracts.
2. The facade never implements browser behavior. It serializes lifecycle/configuration commands onto Mosaic's existing generation-bound control path.
3. `MosaicGuestConsoleController+LiveConsole` remains the single parser for guest stdout presentation markers. It recognizes the WebKit marker and delegates the decoded line through a narrow provider API; the provider itself is compiled as a separate mobile-host translation unit.
4. The mobile host owns exactly one real iPadOS `WKWebView` for each guest WebView identity. DOM, JavaScript, CSS, media, URL loading, accessibility, text input, scrolling and GPU composition remain native WebKit behavior.
5. JavaScript callbacks, navigation notifications and custom-scheme requests return through the existing generation-bound JSON control lane.
6. Custom-scheme response bodies and large cookie snapshots use generation-scoped sidecars instead of copying large assets through stdout/JSON.
7. `WKWebsiteDataStore` is hosted too. Cookie get/set/delete and browsing-data clearing execute against the data store of the exact native host WebView; the guest object is only an ABI/callback proxy.
8. Wry creation settings are sent as one allowlisted `webViewConfiguration` envelope. The host buffers the preceding `create`, user-script and message-handler records until this envelope arrives, applies it to `WKWebViewConfiguration`, and only then constructs the real WebView.
9. Native creation is deterministic. There is no timing fallback and Mosaic never globally replaces the implementation of the system `WKWebView initWithFrame:configuration:` method.
10. No Tauri application name, bundle identifier or version is special-cased. The boundary is framework-level and reusable by other Rust applications consuming the same WebKit/AppKit contracts.

## Creation configuration

Wry configures WebKit before creating its WebView. Mosaic preserves that ordering even though the real WebView lives in another process.

The guest emits `create` first because that is where the Mosaic facade obtains its WebView identity. Any immediately following scripts/handlers are temporarily buffered by the host. After the facade constructor returns through the Rust/Objective-C wrapper chain, it emits exactly one `webViewConfiguration` record containing reviewed, serializable creation metadata.

The initial envelope covers:

- default, non-persistent or identifier-backed `WKWebsiteDataStore` mode;
- `allowsContentJavaScript`;
- audiovisual media user-action policy;
- app-bound-domain navigation mode when requested;
- element fullscreen support;
- reviewed Wry preference keys such as picture-in-picture, fullscreen fallback, inactive scheduling policy, tab focus and developer extras;
- reviewed configuration keys such as background drawing and inline media playback.

The host uses an explicit allowlist. Arbitrary guest KVC is never forwarded into the host process. Non-default storage modes fail closed when the corresponding native WebKit API is unavailable instead of silently changing persistence semantics.

## Runner lease binding

Every hosted-WebView record carries the same `inputKey` used by the active runner lease. The host validates it with `MOSAICRunnerTransportKeyParse` and resolves the slot app-group with `MOSAICRunnerAppGroupForInputKey` before materializing a WebView.

A malformed, legacy or stale key cannot create host WebKit state. Subsequent records must match the exact key stored on that state. A callback from an older slot generation therefore cannot be delivered to a later guest reusing the slot.

Sidecars live under the exact slot app-group and generation key and are removed by the receiver after consumption.

## Rust-specific compatibility rules

Tauri is the first consumer, but the bridge treats Rust/`objc2` behavior as a compatibility class rather than as application hacks:

- Objective-C class and selector ABIs exposed to Rust must be exact; permissive `forwardInvocation:` fallback is not an acceptable replacement for typed Wry calls.
- Blocks supplied by Rust are retained only for the matching asynchronous operation and complete at most once.
- Script-message and custom-scheme delegate ownership follows the semantics expected by Wry/`objc2`.
- The guest WebView registry uses weak values so Rust/Wry ownership controls facade lifetime; destruction invalidates pending custom-scheme tasks.
- `didCommitNavigation`, navigation-response policy, back/forward state, title updates and web-content-process termination are forwarded because Wry relies on them for injection, downloads and lifecycle callbacks.
- Modern `-[NSApplication activate]` reuses Mosaic's generic AppKit activation state.
- Wry synchronously waits for some Cocoa operations while pumping `NSRunLoop`. Mosaic services the existing control lane during those bounded waits so native callbacks can complete without a special cookie thread or second transport.
- Rust panic/abort/process-exit behavior remains under the existing embedded-exit guard.
- Unsupported WebKit selectors fail visibly rather than being silently fabricated.

These are the first reusable `Rust ↔ Objective-C` edge-case rules for Mosaic.

## Transport contract

Guest → host messages are one-line JSON records prefixed with `__MOSAIC_WEBVIEW__`. Current operations include:

- `create`, `webViewConfiguration`, `destroy`, `setFrame`, `setVisible`;
- `addUserScript`, `addScriptMessageHandler` and their removals;
- `navigate`, `loadHTML`, `evaluateJavaScript`, reload/back/forward;
- `schemeResponse`, `schemeData`, `schemeFinish`, `schemeFailure`;
- navigation decisions;
- `cookieGetAll`, `cookieSet`, `cookieDelete`, `dataStoreClear`;
- typed runtime settings such as page zoom, user agent and inspectability.

Host → guest events reuse `MOSAICSendGuestInputEvent`:

- `webViewScriptMessage`;
- `webViewSchemeRequest`, `webViewSchemeStop`;
- `webViewNavigationPolicy`, `webViewNavigationResponsePolicy`, `webViewNavigationEvent`;
- `webViewJavaScriptResult`;
- `webViewState`, `webViewTitleChanged`, `webViewContentProcessTerminated`;
- `webViewCookieResult`, `webViewCookieAck`, `webViewDataStoreAck`.

The protocol is intentionally independent of Tauri versions.

## Integration with the mobile host

Hosted WebKit is compiled as `MosaicGuestConsoleController+HostedWebView.mm` and appears explicitly in `MOSAIC_MOBILE_HOST_SOURCES`. `LiveConsole` imports only `MosaicGuestConsoleController+HostedWebView.h` and calls `MOSAICConsumeHostedWebViewRunnerLine` for matching records.

This keeps the existing output parser authoritative while decoupling WebKit implementation churn from TextKit/HUD fixes. It also means the new bounded-console and scroll-stability changes from `main` are preserved unchanged around the small delegation point.

## Security and lifecycle

- Host state exists only for a validated slot+generation lease.
- Sidecar path components are Mosaic-generated and constrained to the lease directory.
- Arbitrary KVC is not forwarded; only reviewed Wry keys are mapped.
- Custom-scheme requests do not grant the host arbitrary guest file access. The Rust handler remains the authority producing the response.
- Navigation-policy blocks have bounded fallback behavior only while the exact hosted state is live.
- Destroying a hosted WebView removes native presentation state and invalidates pending callbacks/tasks.

## Validation

`tests/hosted_webkit_contract.py` locks the architecture invariants: native WebKit may only be materialized in the mobile host, the provider must remain a separate source module, `LiveConsole` may not include the implementation, creation must be slot-bound and deterministic, the old timed/global data-store hooks must remain deleted, Rust lifetime/navigation contracts must remain present, and cookie/data-store operations must remain host-backed.

`.github/workflows/hosted-webkit-contract.yml` syntax-checks the composed facade against the iPhoneOS SDK and runs the structural contract tests.

## Consequences

- Tauri gets native iPad WebKit quality and performance without a browser-engine port.
- Touch, keyboard, text input, accessibility, scrolling and WebKit compositing stay native.
- Cookie and browsing-data behavior belongs to the same native WebKit data store that performs URL loading.
- Incognito and identifier-backed profiles preserve their native storage model.
- The bridge follows Mosaic's slot lease/security model instead of carrying legacy shared transport fallbacks forward.
- New Wry preferences can be added as small reviewed semantic adapters rather than application-specific shims.
- Mosaic gains a reusable Rust/Objective-C compatibility boundary that exposes ownership, callback, run-loop and threading edge cases early.
