# ADR 0019 — Frontend-owned touch input engine

Status: Accepted

## Context

Mosaic already has a shared guest-coordinate contract and a low-latency typed input transport, but direct touch semantics still lived inside the UIKit presentation view. Single-touch state, two-finger promotion, cancellation and scroll behavior therefore depended on UIKit gesture recognizers and controller-local flags.

That coupling created three architectural problems:

- another frontend would have to reimplement touch arbitration and could subtly disagree with iOS;
- gesture-recognizer state could affect guest pointer lifecycle even though the guest backend only needs normalized pointer/scroll actions;
- the most failure-sensitive rules — especially closing a provisional click when multi-touch begins and never stranding a pressed button — were difficult to test without UIKit.

## Decision

Touch semantics are owned by the platform-neutral `mosaic::runtime::TouchInputEngine`.

Platform adapters provide fixed-layout `TouchSample` frames containing a stable contact id, phase, precise host-space position, timestamp, tool type and optional pressure/radius metadata. The engine owns contact state and emits backend-neutral `TouchAction` records:

- `PointerDown`
- `PointerMove`
- `PointerUp`
- `Scroll`

The engine is allocation-free and keeps a fixed contact table. It does not import UIKit, AppKit, Qt, the guest transport or a rendering API.

### Pointer lifecycle

A single direct contact begins one pointer sequence. Sub-pixel positions are retained exactly.

When a second contact appears, an active direct pointer sequence is closed before the engine enters scroll mode. This guarantees that promoting a touch into a gesture cannot leave the guest with a stuck mouse button.

When a multi-touch gesture collapses back to one contact, the remaining finger is suppressed until every contact has been released. Mosaic does not reinterpret the surviving finger as a fresh click or drag.

Cancellation is fail-safe: a direct sequence always receives its matching `PointerUp` before state is reset.

### Multi-touch scrolling

Two or more active contacts are treated as a scroll gesture. Scroll deltas are derived from contact-centroid movement rather than a UIKit `UIPanGestureRecognizer` translation. This keeps gesture behavior frontend-owned and makes simultaneous contact updates deterministic.

The scroll policy contains gain and Y-direction conventions. A tiny numerical epsilon removes floating-point noise only; it is not a dead zone, so meaningful sub-pixel movement remains available.

### UIKit adapter

`MosaicGuestInputView` now acts only as an iOS adapter:

- maps `UITouch` identity and tool metadata into `TouchSample`;
- preserves precise and coalesced hardware samples for single-contact movement;
- submits multi-contact changes as one frame so centroid calculations see a coherent contact set;
- translates returned actions into the existing typed guest input transport.

No `UIPanGestureRecognizer` is used for guest scrolling.

## Validation

`touch_input_engine_contracts` covers:

- exact sub-pixel single-touch down/move/up;
- direct-pointer closure when a second contact appears;
- centroid-based two-finger scrolling;
- suppression of the remaining finger after a multi-touch gesture collapses;
- simultaneous two-contact start without a transient click;
- cancellation without stranded button state;
- rejection of non-finite contact coordinates.

## Consequences

- touch behavior is independent of AppKit, Qt and the rendering backend;
- new frontends can reuse the same gesture policy rather than reproducing UIKit behavior;
- pointer lifecycle invariants are unit-testable on non-Apple hosts;
- UIKit becomes a thin source adapter instead of the owner of touch semantics;
- the existing coordinate mapping and mmap input transport remain unchanged and can evolve independently.
