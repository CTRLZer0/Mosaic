# ADR 0019 — Frontend-owned touch input engine

Status: Accepted

## Context

Mosaic already has a shared guest-coordinate contract and a low-latency typed input transport, but direct touch semantics still lived inside the UIKit presentation view. Single-touch state, two-finger promotion, cancellation and scroll behavior therefore depended on UIKit gesture recognizers and controller-local flags.

The external-display phone controller had a related problem: relative pointer acceleration was calculated directly from `UIPanGestureRecognizer.velocity`, so another controller frontend could not reproduce the same pointer feel without copying UIKit-specific policy.

That coupling created several architectural problems:

- another frontend would have to reimplement touch arbitration and could subtly disagree with iOS;
- gesture-recognizer state could affect guest pointer lifecycle even though the guest backend only needs normalized pointer/scroll actions;
- relative pointer acceleration depended on a UIKit-derived velocity rather than source-neutral samples;
- the most failure-sensitive rules — especially preventing transient clicks during gesture promotion and never stranding a pressed button — were difficult to test without UIKit.

## Decision

Direct-touch semantics are owned by the platform-neutral `mosaic::runtime::TouchInputEngine`. Relative trackpad movement is owned by the complementary `mosaic::runtime::TrackpadInputEngine`.

Neither engine imports UIKit, AppKit, Qt, the guest transport or a rendering API.

Platform adapters provide fixed-layout `TouchSample` frames to `TouchInputEngine`, containing a stable contact id, phase, precise host-space position, timestamp, tool type and optional pressure/radius metadata. It emits backend-neutral `PointerDown`, `PointerMove`, `PointerUp` and `Scroll` actions.

`TrackpadInputEngine` instead consumes raw relative deltas, source-surface dimensions, a monotonic timestamp and the current held-button mask. It owns normalized cursor integration, velocity derivation, acceleration and scroll filtering.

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

### Relative trackpad policy

The external-display controller no longer owns the acceleration curve. UIKit supplies only translation samples and a monotonic timestamp; `TrackpadInputEngine` derives speed from those source-neutral values.

The default acceleration curve preserves the previous controller feel: low-speed movement uses precision gain, medium and fast ranges interpolate smoothly, and very high velocity is capped. The first sample of every new gesture deliberately starts at precision gain rather than guessing a platform frame interval or inheriting stale timing from a previous gesture.

Held-button movement receives a modest precision scale so resize handles, sliders, CAD controls and drag targets are easier to place without changing the transport or guest application.

The engine integrates movement directly in normalized `[0, 1]` content coordinates and reports the **effective** delta after edge clipping, preventing cursor overshoot from contaminating frontend state.

Timestamp handling is fail-soft. Duplicate or out-of-order callbacks use precision behavior instead of manufacturing artificial speed. An out-of-order timestamp is not promoted to the timing anchor, so the next monotonic sample recovers velocity from the last trustworthy timestamp. Gesture end/cancel/failure also clears timing history while preserving the logical cursor, preventing acceleration state from leaking into the next pan.

Two-finger trackpad scrolling uses the same source-neutral policy layer. Tiny perpendicular wobble is removed only when one axis clearly dominates; intentional diagonal scrolling remains two-dimensional. Scroll direction and gain are policy values rather than controller-specific sign flips.

### Pointer lifecycle

A committed direct pointer sequence has exactly one down and one matching up. Entering multi-touch closes an already committed drag before scroll begins. Cancellation of an uncommitted intent produces no fake click; cancellation of a committed **primary** pointer emits its matching release.

Cancellation is contact-specific. A secondary contact being cancelled must never terminate an unrelated primary pointer sequence, including when a frontend disables the optional two-finger-scroll policy.

The transport remains deliberately unaware of these decisions. It receives already-normalized pointer and scroll actions.

### Multi-click boundary

Multi-click counting is intentionally not inferred inside AppKit or Qt from event-delivery timing. Delivery can be delayed or coalesced, so a backend-side timer would make double-click behavior dependent on transport scheduling rather than user intent.

A future multi-click extension must therefore be implemented atomically across the frontend click tracker, typed event contract, binary ring, JSON fallback, AppKit consumer and Qt QPA consumer. This ADR deliberately leaves the current transport ABI unchanged rather than introducing partially-consumed click-count metadata.

### UIKit adapters

`MosaicGuestInputView` acts as an iOS contact-source adapter:

- maps `UITouch` identity and tool metadata into `TouchSample`;
- preserves precise and coalesced hardware samples for single-contact movement;
- submits multi-contact changes as one frame so centroid calculations see a coherent contact set;
- schedules the engine's short armed-pointer deadline without owning gesture policy;
- translates returned actions into the existing typed guest input transport.

The adapter has its own contract and implementation under `apps/mobile-host/include/runtime/input` and `apps/mobile-host/src/runtime/input`. `MosaicGuestConsoleController` only embeds it and wires its normalized mouse/key/scroll callbacks into guest coordinate mapping and transport. The controller therefore no longer contains UIKit touch arbitration, hardware-key mapping or `TouchInputEngine` state.

Because the input view is now a real runtime-input surface, the Qt software-keyboard bridge references `MosaicGuestInputView` directly. It no longer needs KVC to recover `guestImageView` or `NSClassFromString` to find the private input class.

The phone external-display controller similarly treats its pan recognizers as sampling adapters. It no longer consumes recognizer velocity to decide pointer acceleration; translation and timestamp are passed into `TrackpadInputEngine`, and only the resulting normalized cursor/scroll actions are routed to the guest.

No guest backend owns touch or trackpad gesture semantics.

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

`trackpad_input_engine_contracts` covers:

- precision gain for an un-timed first sample;
- continuous velocity-based acceleration;
- high-speed gain bounding;
- held-button precision scaling;
- normalized cursor clamping and effective edge delta;
- duplicate/out-of-order timestamp safety and monotonic recovery;
- dominant-axis scroll stabilization without breaking diagonal scrolling;
- rejection of non-finite samples and malformed source dimensions;
- policy sanitization;
- 12,000 deterministic irregular pointer samples with intermittent drag and scroll, asserting finite bounded gain and normalized cursor invariants throughout.

## Consequences

- direct touch and relative trackpad behavior are independent of AppKit, Qt and rendering backends;
- new frontends can reuse the same input policies rather than reproducing UIKit behavior;
- desktop-like tap, drag, scroll and secondary-click semantics are decided before the backend sees an event;
- Apple Pencil/palm arbitration is deterministic and unit-testable outside UIKit;
- external-display cursor acceleration no longer depends on `UIPanGestureRecognizer.velocity`;
- UIKit acquisition is physically isolated from guest presentation rather than merely logically separated inside one controller file;
- the existing coordinate mapping and mmap input transport remain unchanged and can evolve independently.
