# ADR 0017 — Low-latency guest input transport

Status: Accepted

## Context

ADR 0016 made pointer geometry deterministic, but coordinate correctness and input latency are separate problems.

The original mobile transport appended every normalized input event as one JSON line under the runner app-group container. A pointer move therefore paid for dictionary/JSON serialization plus `open`, `write` and `close` on every event. The guest then polled that file from the AppKit loop, whose normal run-loop wait could be as long as 50 ms. Accurate coordinates could consequently still feel delayed or uneven.

Menu snapshots/actions and other control traffic are rare and benefit from the debuggability of the existing JSON channel. Pointer, scroll and keyboard events are high-frequency and do not.

## Decision

Mosaic splits guest input into a binary data plane and a JSON control plane.

### Binary data plane

`mosaic/core/InputRing.h` defines a dependency-neutral, fixed-layout SPSC ring shared by the mobile host and the AppKit compatibility framework.

The ring is:

- mmap-backed in the runner application-group container;
- fixed capacity and fixed record size;
- allocation-free at the ring push/pop layer;
- published with acquire/release atomics;
- versioned and guarded by a magic commit marker;
- keyed by the existing guest input/session key.

The host opens, sizes and maps a ring once per guest input key. After that, a pointer/scroll/key event does not reopen the transport file or serialize JSON. Multiple UIKit/remote-input callers are serialized by a small host-side unfair lock before entering the single-producer ring, preserving the SPSC memory model.

The ring reserves 128 entries for critical transitions. Coalescible `mouseMove` and scroll traffic starts dropping before those reserved entries are consumed. A motion burst therefore cannot fill the entire queue and immediately strand a pending button/key transition.

The writer never overwrites unread records. Reaching the absolute capacity is diagnosed through `dropped_records`.

### Public routing surface

UI presenters continue to call the existing `MOSAICSendGuestInputEvent` entry point. The implementation routes supported high-frequency events to the ring and preserves the original JSON writer as the slow/control fallback.

This deliberately avoids separate input policies for iPhone, iPad, external-display control and future presenters.

If mmap/app-group setup is unavailable, the event falls back to JSON. A coalescible event is considered intentionally dropped only when a valid mapped ring is under backpressure.

The binary record carries up to 96 bytes of UTF-8 key/text data. A larger `insertText:` payload, such as a paste or IME commit, is never truncated or split at an arbitrary UTF-8 boundary: the fast path rejects it and the public router sends the complete payload through JSON instead.

The current Objective-C presenter API still materializes its small normalized event dictionary before entering the router. This is no longer serialized on the binary path. A future typed presenter API may remove that final host-side object allocation without changing the ring ABI or guest behavior.

If even the 128-slot critical reserve is exhausted, a critical transition degrades to the JSON fallback rather than being silently lost. That state represents severe consumer starvation; ordering between an already queued ring backlog and the fallback record is not promised. Device diagnostics should treat non-coalescible ring exhaustion as a transport-health fault, not as ordinary backpressure.

### Guest wakeup

The AppKit compatibility process does not continuously poll for ring creation.

Before the ring exists it watches the shared input directory using a vnode dispatch source. Creation/extension of the ring wakes the guest, which maps and validates it. A short delayed retry closes the `ftruncate` versus metadata-publication race.

After attachment, an `NSTimer` in `NSRunLoopCommonModes` drains the ring at 120 Hz. This wakes the AppKit run loop independently of the legacy 50 ms JSON/control polling interval without forcing the entire application loop to spin at a higher frequency.

The runner sets `MOSAIC_GUEST_FRAME_KEY` before compatibility frameworks are loaded, so the AppKit transport constructor resolves the same per-request key used by the host ring producer.

### Drain behavior

Each 120 Hz drain is bounded to 256 records.

Consecutive pointer-move records with the same button state collapse to their newest point. Consecutive compatible scroll records accumulate their deltas and retain the newest pointer location. Button/key transitions flush pending coalescible records first, preserving transition order.

The binary consumer constructs `NSEvent` directly. It does not rebuild an intermediate JSON dictionary for pointer/scroll events.

### Control plane

The existing JSONL channel remains for:

- menu snapshot requests;
- menu actions;
- unsupported/rare control records;
- oversized text input that cannot fit losslessly in a fixed binary record;
- degraded fallback when the fast transport cannot be established.

Keeping the control plane readable is useful for diagnostics and does not affect pointer hot paths.

## Isolation boundary

The current branch still uses the legacy `group.dev.mosaic.shared` runner namespace. The fast ring does **not** change that fact and does not enable concurrent guests.

When runner-slot transport becomes generation-bound end-to-end, each ring must move into the lease-specific application-group/endpoint namespace. The ring ABI itself is intentionally independent of that namespace choice. The AppKit attach point must also move from the current process-global legacy group to the active lease descriptor before concurrent runners are enabled.

## Validation

`input_ring_contracts` covers:

- initialization/version validation;
- FIFO payload and sequence publication;
- pending-count behavior;
- the coalescible soft limit;
- the reserved critical region;
- absolute full-ring rejection without unread overwrite;
- wraparound across multiple ring capacities.

The shared ring header is valid as both C11 and C++20 and has been compile-smoked with `-Wall -Wextra -Werror -pedantic`.

End-to-end device validation must additionally measure physical HID/touch-to-`NSEvent` latency and verify long drags, rapid button transitions and sustained scroll bursts.

## Consequences

- hot pointer input no longer performs JSON serialization or per-event file open/close;
- the normal AppKit 50 ms control-poll cadence no longer determines pointer latency;
- geometry from ADR 0016 remains unchanged and independently testable;
- backpressure behavior is explicit and bounded;
- large text commits remain lossless through the fallback path;
- the legacy JSON transport remains available as a fail-safe and control channel;
- slot-aware transport remains a separate isolation prerequisite rather than being implied by this optimization.
