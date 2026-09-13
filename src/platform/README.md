# Mosaic host platform boundary

`src/platform` is reserved for host-specific facilities used by the otherwise host-agnostic Mosaic runtime.

Current production host:

- `ios/` — iOS/iPadOS integration used by the mobile runtime.

Reserved future hosts:

- `common/` — host contracts and genuinely host-neutral adapter helpers;
- `linux/` — future Linux implementations;
- `windows/` — future Windows implementations.

The desktop directories are intentionally scaffold-only. They are not active build targets and do not claim compatibility.

## Ownership rule

Guest behavior belongs in the guest module that owns it. `src/platform` should only implement host facilities.

Examples:

- `NSWindow` behavior belongs in AppKit/WindowServer; creating the real host window belongs here.
- Darwin path and container semantics belong in VFS/process compatibility; opening a host backing file belongs here.
- OpenGL/Metal guest semantics belong in graphics compatibility; creating the host presentation surface belongs here.
- guest keyboard events belong in the input model; collecting UIKit/Wayland/Win32 events belongs here.

Do not place application-specific fixes in `src/platform`.

## Invariants

1. Guest-facing code must not include UIKit, Wayland/X11 or Win32 headers directly.
2. Host adapters must report capabilities honestly and fail explicitly when unsupported.
3. Adding a new host must not change guest-visible behavior for existing hosts.
4. Abstractions should be extracted from real Mosaic requirements, not designed speculatively.
5. iOS remains the reference implementation until the mobile compatibility target is mature.

See `docs/MULTIPLATFORM_HOST_ROADMAP.md` for the dormant Linux/Windows plan and activation criteria.
