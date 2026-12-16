# Mosaic host platform boundary

`src/platform` contains host-specific facilities used by the otherwise host-agnostic Mosaic runtime.

Active hosts:

- `ios/` — iOS/iPadOS integration used by the mobile runtime;
- `windows/` — Win32 host facilities used by the active desktop runtime.

Reserved host areas:

- `common/` — host contracts and genuinely host-neutral adapter helpers;
- `linux/` — dormant Linux host scaffold only (opt-in manifest target, no backend implementations or guest support).

Windows is no longer scaffold-only. Host facilities that directly depend on Win32 belong under `src/platform/windows`, while guest-facing Darwin semantics remain owned by their runtime/module and may use local `windows/` implementation directories. The static Linux host-boundary audit is in `docs/LINUX_HOST_BOUNDARY_AUDIT.md`; the dormant Linux scaffold manifest lives in `src/platform/linux/include/mosaic/platform/linux/HostScaffold.h`.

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
5. iOS remains the reference implementation while Windows validates the same host-neutral contracts on desktop.

See `docs/MULTIPLATFORM_HOST_ROADMAP.md` for the broader multiplatform architecture and remaining host milestones.
