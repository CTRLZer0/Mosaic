# Mosaic compatibility shims

The iOS shims are grouped by SDK category so the source layout matches the
runtime registry and the Xcode targets that package each compatibility surface.

| Category | Purpose |
| --- | --- |
| `system` | libSystem and dynamic-loading facades |
| `appkit` | AppKit and optional macOS UI classes |
| `foundation` | CoreFoundation additions |
| `graphics` | CoreGraphics and native-framework umbrella surfaces |
| `hardware` | IOKit compatibility |
| `audio` | AudioUnit compatibility |
| `media` | CoreMediaIO compatibility |
| `input` | HIToolbox compatibility |

The shared C++ `ShimRegistry` is the source of truth for SDK, category,
runtime install name and implementation state. A surface is marked as a
`CompatibilityFallback` until it has a functional Mosaic backend; this keeps
compatibility reports honest and makes the remaining reimplementation work
visible.
