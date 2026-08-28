# ADR 0016 — Unified guest input geometry

Status: Accepted

## Context

Guest pointer input previously mixed three coordinate spaces without one shared contract:

- UIKit view coordinates on the host;
- rendered framebuffer/IOSurface dimensions;
- AppKit logical window coordinates in the guest.

The host-side image path used aspect-fit math, while the Metal presenter filled its entire view. On mismatched aspect ratios the visible pixels and input transform could therefore disagree. Pointer events outside the computed content rectangle were also dropped unconditionally, which could lose move/up events during a drag and leave a guest button state inconsistent.

The external-display phone trackpad had a second problem: its normalized guest coordinates were converted back into host-view coordinates and then transformed again. That introduced artificial letterbox dead zones. Its relative pointer gain was also fixed, making fine targeting too sensitive while long movements felt slow.

## Decision

Mosaic uses one allocation-free geometry contract in `mosaic/runtime/InputGeometry.h`.

### Coordinate spaces

1. **Host container** — UIKit points occupied by the guest presentation view.
2. **Source surface** — framebuffer/IOSurface dimensions used to determine aspect ratio.
3. **Guest logical space** — coordinates consumed by the AppKit input bridge.

`aspectFitInputRect()` computes the presentation viewport. `mapHostPointToGuest()` maps an absolute host point through that viewport into guest logical coordinates. The upper bound is kept strictly below the logical extent so a right/bottom edge cannot become an out-of-range coordinate after scaling.

The Metal renderer uses the same aspect-fit calculation for its `MTLViewport`. The pixels visible to the user and the transform used for hit testing therefore share the same geometry.

The guest AppKit boundary validates that incoming coordinates are finite and clamps them to strict logical upper bounds before converting UIKit's top-down Y coordinate into AppKit's bottom-up window coordinate space. Invalid `NaN`/infinite payloads are dropped rather than propagated into guest event handling.

### Pointer lifecycle

A new pointer-down must begin inside the rendered guest content. Letterbox/background pixels do not create a guest click.

Once a button sequence has begun, move and up events are projected to the nearest content edge if the pointer leaves the viewport. This preserves continuous drags and guarantees that crossing a letterbox strip cannot silently discard the release event.

Scroll gestures are also clamped to the closest content edge because they are continuous interactions.

### Touch precision

Direct touch uses `UITouch` precise locations when available. UIKit coalesced hardware samples are consumed during movement, while predicted samples are deliberately not used because a speculative point can overshoot small guest controls.

The current JSONL/file-backed input transport is a separate latency constraint. Geometry correctness must not depend on transport implementation, and a future persistent/batched input channel can reduce pointer I/O overhead without changing this mapping contract.

No smoothing filter is applied to absolute mouse/hover coordinates. Filters that lag behind the physical pointer make desktop UI targeting less accurate even if they reduce visible noise.

### Remote trackpad

The phone controller already expresses its cursor in normalized guest-content coordinates. `mapNormalizedPointToGuest()` therefore maps it directly to guest logical space instead of routing it through the host presentation rectangle again.

The phone trackpad uses a velocity-adaptive gain curve:

- low gain for slow micro-adjustments;
- progressive gain for ordinary movement;
- higher gain only for fast flicks.

There is no dead zone, so sub-pixel/slow movement is retained.

## Validation

`input_geometry_contracts` covers:

- aspect-fit viewport construction;
- exact center mapping;
- rejection of a new pointer sequence in letterbox space;
- edge projection for active drags;
- strict logical upper bounds;
- normalized remote-input mapping without host letterbox distortion.

The geometry helper is platform-neutral C++ and can be compiled/tested without UIKit.

## Consequences

- Metal and image-backed guest presentations use the same pointer geometry.
- Touch, mouse and external trackpad no longer maintain separate transform implementations.
- Input behavior is deterministic across iPhone, iPad and external displays.
- The mapping layer remains allocation-free and suitable for pointer hot paths.
- Transport latency is a separate concern from coordinate correctness and can be optimized independently without changing this contract.
