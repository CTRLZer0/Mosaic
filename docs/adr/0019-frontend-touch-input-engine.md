# ADR 0019 — Frontend-owned touch input engine

Status: Accepted

## Context

Mosaic already has a shared guest-coordinate contract and a low-latency typed input transport, but direct touch semantics still lived inside the UIKit presentation view. Single-touch state, two-finger promotion, cancellation and scroll behavior therefore depended on UIKit gesture recognizers and controller-local flags.

That coupling created three architectural problems:

- another frontend would have to reimplement touch arbitration and could subtly disagree with iOS;
- gesture-recognizer state could affect guest pointer lifecycle even though the guest backend only needs normalized pointer/scroll actions;
- the most failure-sensitive rules — especially preventing transient clicks during gesture promotion and never stranding a pressed button — were difficult to test without UIKit.

## Decision

Touch semantics are owned by the platform-neutral `mosaic::runtime::TouchInputEngine`.

Platform adapters provide fixed-layout `TouchSample` frames containing a stable contact id, phase, precise host-space position, timestamp, tool type and optional pressure/radius metadata. The engine owns contact state and emits backend-neutral `TouchAction` records:

- `PointerDown`
- `PointerMove`
- `PointerUp`
- `Scroll`

The engine is allocation-free and keeps a fixed contact table. It does not import UIKit, AppKit, Qt, the guest transport or a rendering API.

### Intent-aware direct pointer

A new finger is initially an **armed pointer intent**, not an immediately committed mouse-down. The default chord window is only 45 ms.

This solves a subtle desktop-emulation failure mode: if a user intends to place two fingers for scrolling, the first finger must not leak a tiny left click before the second contact arrives.

The armed state is resolved in one of three ways:

1. meaningful movement commits immediately and emits `PointerDown` followed by the precise move, so drag latency is not tied to the chord timer;
2. a stationary finger that survives the short chord window can be committed by the frontend through `advanceTime()`, preserving press-and-hold semantics without embedding a scheduler in the engine;
3. release before commitment becomes an atomic `PointerDown`/`PointerUp` tap at the stable initial targeting point.

Stylus and indirect-pointer contacts bypass the finger chord delay by default because their intent is already unambiguous and latency matters more.

### Multi-touch scrolling and secondary click

Two or more accepted finger contacts become a scroll gesture. Scroll deltas are derived from contact-centroid movement rather than a UIKit `UIPanGestureRecognizer` translation.

A small gesture-intent threshold absorbs placement jitter before scrolling activates. Crucially, once that threshold is crossed, the first scroll event contains the **entire centroid movement from the gesture origin**, so the threshold does not discard real motion or reduce precision after intent is known.

A short, stationary two-finger chord becomes a secondary-button click at the contact centroid. Because the first finger is still provisional during the chord window, this does not require emitting a transient left click first.

Secondary-click qualification tracks both centroid motion and each contact's travel from its own gesture anchor. This matters for symmetric pinch/rotate-like motion: two fingers can move significantly while their centroid stays nearly stationary. Such motion is not allowed to collapse into a right click on release. Adding a third contact also immediately disqualifies the secondary-click candidate.

When a multi-touch gesture collapses back to one contact, the remaining finger is suppressed until every contact has been released. Mosaic does not reinterpret the surviving finger as a fresh click or drag.

### Palm and stylus arbitration

Large new finger contacts can be rejected as palms before they enter gesture state. Radius changes on an already accepted contact never invalidate that contact mid-gesture.

While a stylus is active, incidental finger contacts are ignored by default. A newly arriving stylus can also preempt provisional finger state without manufacturing a click, which prevents a resting palm from promoting Pencil input into a two-finger scroll.

Pressure, radius, tool type and timestamps stay in the frontend contract even when the current guest transport only consumes pointer position/buttons. This keeps future native-touch or pressure-aware adapters from requiring another policy redesign.

### Pointer lifecycle

A committed direct pointer sequence has exactly one down and one matching up. Entering multi-touch closes an already committed drag before scroll begins. Cancellation of an uncommitted intent produces no fake click; cancellation of a committed **primary** pointer emits its matching release.

Cancellation is contact-specific. A secondary contact being cancelled must never terminate an unrelated primary pointer sequence, including when a frontend disables the optional two-finger-scroll policy.

The transport remains deliberately unaware of these decisions. It receives already-normalized pointer and scroll actions.

### UIKit adapter

`MosaicGuestInputView` acts as an iOS contact-source adapter:

- maps `UITouch` identity and tool metadata into `TouchSample`;
- preserves precise and coalesced hardware samples for single-contact movement;
- submits multi-contact changes as one frame so centroid calculations see a coherent contact set;
- schedules the engine's short armed-pointer deadline without owning gesture policy;
- translates returned actions into the existing typed guest input transport.

No `UIPanGestureRecognizer` owns guest scrolling semantics.

## Validation

`touch_input_engine_contracts` covers:

- delayed stationary commit and exact sub-pixel coordinates;
- movement-triggered drag commitment before the timer;
- atomic fast taps;
- second-finger promotion without transient left click;
- direct-pointer closure when multi-touch starts after commitment;
- centroid-based scrolling with full first delta;
- two-finger secondary click;
- post-scroll remaining-finger suppression;
- cancellation of armed and committed states;
- palm rejection;
- stylus priority and low-latency immediate commitment;
- rejection of non-finite contact coordinates;
- deterministic randomized pointer-lifecycle stress.

`touch_input_edge_case_contracts` adds focused regressions for:

- symmetric pinch motion with a stationary centroid never becoming a secondary click;
- secondary-contact cancellation never releasing an unrelated primary pointer when two-finger scrolling is disabled.

## Consequences

- touch behavior is independent of AppKit, Qt and the rendering backend;
- new frontends can reuse the same gesture policy rather than reproducing UIKit behavior;
- desktop-like tap, drag, scroll and secondary-click semantics are decided before the backend sees an event;
- Apple Pencil/palm arbitration is deterministic and unit-testable outside UIKit;
- UIKit becomes a source/scheduler adapter instead of the owner of touch semantics;
- the existing coordinate mapping and mmap input transport remain unchanged and can evolve independently.
