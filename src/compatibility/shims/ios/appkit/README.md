# Mosaic AppKit compatibility surfaces

Mosaic is distributed under the GNU Affero General Public License v3.0
(SPDX: AGPL-3.0-only).

This directory keeps the AppKit compatibility layer split by responsibility:

| Surface | Source | Ownership |
| --- | --- | --- |
| Core runtime | MosaicAppKitCompat.m | Application lifecycle, responder chain, views, and windows |
| Input surface | MosaicAppKitInput.m | Event objects and append-only host input delivery |
| OpenGL surface | MosaicAppKitOpenGL.m | EAGL-backed context, framebuffer readback, and frame publication |
| Fallback runtime | MosaicAppKitRuntime.m | Missing-selector diagnostics; permissive ABI-unsafe fallback is opt-in only |
| Typed controls | MosaicAppKitControls.m | Stateful typed behavior for common Qt/Cocoa controls and cells |
| Menus | MosaicAppKitMenus.m | Stateful menu trees, menu-item metadata, and target/action dispatch |
| Pasteboard | MosaicAppKitPasteboard.m | Typed pasteboard/items with object conversion and opportunistic host clipboard sync |
| Workspace | MosaicAppKitWorkspace.m | Current-process application metadata and conservative workspace capability reporting |
| Data exports | MosaicAppKitData.m | AppKit constants, notification names, and scalar accessibility entry points |
| Generated exports | MosaicAppKitGeneratedSymbols.m | Reproducible generated symbols; do not hand-edit the block |
| Optional classes | MosaicAppKitOptionalSurfaces.m | Appearance, colors, images, screen, panels, text view, Touch Bar, and desktop probes |
| Metal presentation | ../graphics/MosaicMetalSurface.m | CAMetalLayer capture and IOSurface publication |

New compatibility work should be added to the smallest matching surface. A
guest-facing symbol must remain in exactly one source file; aliases and SDK
routing belong in the loader/runtime layer, not in an AppKit class surface.

Unknown selectors must not receive fabricated generic method signatures in
normal operation. Scalar and struct ABIs differ from object ABIs, so a missing
selector should either gain an explicit typed implementation or fail loudly.
`MOSAIC_APPKIT_PERMISSIVE_FALLBACK=1` exists only as a development tracing
escape hatch and must not be treated as compatibility coverage.

Compatibility methods must also report capability truthfully. APIs that iOS or
the app-extension runner cannot perform (for example arbitrary desktop app
launching through `NSWorkspace`) should return failure or nil rather than a
synthetic success. This keeps compatibility reports and guest behavior aligned.
