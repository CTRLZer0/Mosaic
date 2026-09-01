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

Ring ABI v2 assigns one previously reserved record byte to transport flags. A stale ring from an older ABI is not rewritten in place: the producer unlinks and recreates the ring inode. This both discards stale counters/records and generates a namespace event visible to a guest that may already be waiting after rejecting the old version.

### Filesystem transport boundary

The mmap ring and ordered text sidecars are inside an application-group container that is also visible to the guest runner. The host must therefore not treat path strings inside that namespace as inherently trustworthy.

Both producer and consumer walk the transport hierarchy with directory file descriptors. Every intermediate component is opened with `O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC`, and final ring/sidecar files are opened relative to the verified parent with `openat` plus `O_NOFOLLOW`. Ring and sidecar consumers additionally require a regular file with the exact/bounded expected size before mapping or reading it.

This applies to:

- `MosaicRunner/input/<input-key>.ring` creation, stale-ABI replacement and mmap attach;
- the vnode watcher, which observes an already-open verified `input` directory descriptor rather than reopening a composed path;
- `MosaicRunner/input-text/<input-key>/<token>.utf8` creation, read and deletion.

The design prevents an untrusted guest from replacing an intermediate directory with a symlink and redirecting host transport I/O outside the intended namespace. Ring replacement and sidecar cleanup use `unlinkat` against the verified parent descriptor.

### Typed host producer

`MosaicInputTransport.h` exposes `MOSAICGuestInputEvent`, a fixed-layout 56-byte POD description of pointer, scroll and key metadata. It intentionally contains no Objective-C object pointers. Keyboard text is supplied separately because pointer/scroll events should not participate in ARC object traffic at all.

The primary iPad/iPhone guest presenter, the external-display controller path and the Terminal bridge use `MOSAICSendGuestTypedInputEvent` directly. The common pointer path is therefore:

`UIKit sample → geometry mapping → stack record → ring lookup → atomic ring push`

It no longer creates an `NSDictionary`, boxes coordinates into `NSNumber`, or dispatches event kinds through `NSString` comparisons.

The attached-ring cache is bounded to eight retained mappings. The hot lookup compares the existing application-group and input-key strings directly and does not construct a composite cache key. Filename validation, directory creation, file open/truncate and mmap happen only on a cache miss/session attach.

The older `MOSAICSendGuestInputEvent(NSDictionary *)` surface remains as a compatibility/control API. If it receives a standard pointer/key dictionary, it can still opportunistically encode it into the binary ring; control records remain JSON.

### Ordered text payloads

Ordinary keyboard text up to 96 UTF-8 bytes is stored directly in the fixed ring record.

Larger text, such as paste, IME commits or long Terminal submissions, must not switch to the slower JSON lane merely because it does not fit inline: a following small key event could otherwise enter the ring and overtake it.

For text larger than 96 bytes and up to 1 MiB, the producer therefore uses a session-scoped sidecar:

1. under the same producer lock used for ring publication, encode the complete UTF-8 payload;
2. create/open the sidecar hierarchy with no-follow directory FDs;
3. write `MosaicRunner/input-text/<input-key>/<opaque-token>.utf8` completely and close it;
4. put only the validated opaque token in the next ring record and set `MOSAIC_INPUT_RING_FLAG_TEXT_SIDECAR`;
5. publish that record through the same FIFO ring as every subsequent key transition.

The guest encounters the reference in FIFO order, validates the token, walks the same hierarchy through no-follow directory FDs, requires a regular file no larger than 1 MiB, reads the complete payload, unlinks the single-use file, decodes UTF-8 and only then constructs the corresponding `NSEvent`.

If ring publication fails after a sidecar was created, the producer removes that sidecar immediately.

Because the token is scoped under the launch input key, an abandoned sidecar from a crashed run cannot be consumed by a different launch. Generation-bound runner-slot sanitization remains the eventual place to remove stale sidecars left by process death between sidecar creation and consumption.

### Degraded fallback semantics

If mmap/app-group setup is unavailable, a typed event is converted to JSON only at the fallback boundary. A coalescible event is considered intentionally dropped only when a valid mapped ring is under backpressure.

Text that is invalid UTF-8 for the transport or exceeds the 1 MiB sidecar bound also falls back to the compatibility channel rather than being silently truncated. This is deliberately a degraded path: strict ordering relative to already queued binary records is not promised after sidecar setup failure or an out-of-contract text payload.

If even the 128-slot critical reserve is exhausted, a critical transition likewise degrades to the JSON fallback rather than being silently lost. That state represents severe consumer starvation. Device diagnostics should treat non-coalescible ring exhaustion as a transport-health fault, not as ordinary backpressure.

### Guest wakeup

The AppKit compatibility process does not continuously poll for ring creation.

Before the ring exists it creates/opens the verified `MosaicRunner/input` directory hierarchy through no-follow directory FDs and watches that descriptor with a vnode dispatch source. Creation/extension/replacement of the ring wakes the guest, which opens the final filename with `openat`, validates the regular file and ABI, and then maps it. A short delayed retry closes the `ftruncate` versus metadata-publication race. ABI replacement recreates the ring inode so a guest waiting on an incompatible stale file receives a directory event instead of depending on mmap-write notification behavior.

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
- degraded fallback when the binary transport or bounded sidecar cannot be established.

Keeping the control plane readable is useful for diagnostics and does not affect pointer hot paths.

## Isolation boundary

The current branch still uses the legacy `group.dev.mosaic.shared` runner namespace. The fast ring does **not** change that fact and does not enable concurrent guests.

When runner-slot transport becomes generation-bound end-to-end, each ring and its text-sidecar directory must move into the lease-specific application-group/endpoint namespace. The ring ABI itself is intentionally independent of that namespace choice. The AppKit attach point must also move from the current process-global legacy group to the active lease descriptor before concurrent runners are enabled.

## Validation

`input_ring_contracts` covers:

- initialization/version validation;
- the v2 168-byte record ABI;
- FIFO payload and sequence publication;
- sidecar flag/token metadata surviving publication;
- pending-count behavior;
- the coalescible soft limit;
- the reserved critical region;
- absolute full-ring rejection without unread overwrite;
- wraparound across multiple ring capacities.

The v2 shared ring header has been compile-smoked locally as both C11 and C++20 with `-Wall -Wextra -Werror -pedantic`. This validates the dependency-neutral ABI/header contract, not the signed iOS integration.

The typed producer contract has a compile-time 56-byte size assertion and compile-time checks that its event-kind values remain aligned with the ring ABI.

End-to-end device validation must additionally measure physical HID/touch-to-`NSEvent` latency and verify long drags, rapid button transitions, sustained scroll bursts, hardware keyboard input, ordered long paste/IME delivery, sidecar cleanup, no-follow transport traversal and stale-ring upgrade behavior.

## Consequences

- hot pointer input no longer performs JSON serialization or per-event file open/close;
- primary pointer/scroll producers no longer allocate a normalized Objective-C dictionary per sample;
- the attached-ring cache no longer allocates a composite lookup key per event;
- the normal AppKit 50 ms control-poll cadence no longer determines pointer latency;
- bounded large text remains in the same FIFO ordering domain as subsequent key events;
- sidecar file I/O is paid only by text that exceeds the 96-byte inline record capacity;
- guest-visible transport paths no longer rely on symlink-following path traversal;
- geometry from ADR 0016 remains unchanged and independently testable;
- backpressure behavior is explicit and bounded;
- the legacy JSON transport remains available as a fail-safe and control channel;
- slot-aware transport remains a separate isolation prerequisite rather than being implied by this optimization.
