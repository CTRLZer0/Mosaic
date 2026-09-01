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

## Guest closure audit

Before launching a complex guest, audit its complete Mach-O import closure
against the iOS SDK and the built shim providers:

```sh
python3 scripts/audit_guest_compatibility.py \
  /Applications/ChatGPT.app \
  --shim-root ios/MosaicAOT/.build/sym/Debug-iphoneos \
  --summary --strict
```

The audit also reads the macOS SDK headers automatically (or accepts
`--macos-sdk-root`) so `NSBeep`, `NSRectFill`, and other C functions are not
mistaken for data constants. This prevents the generator from producing a
loader-only export with the wrong ABI.

The command is read-only and returns a non-zero status for required symbols
that are not covered. Use `--output build/compatibility/guest.json` to keep a
machine-readable report for the compatibility review. Weak imports remain
visible as optional gaps instead of being mistaken for launch blockers.

The native side of the report is based on the SDK's text-based export stubs,
including re-exported implementation tables. A framework being present in the
SDK is therefore not treated as proof that every macOS symbol exists on iOS.
Typed or stateful implementations belong in a category-specific shim file;
the umbrella file is reserved for legacy ABI fallbacks and native re-exports.

## Automatic safe exports

The audit can feed `tools/shimgen/shimgen.py` to create deterministic sources
for missing Objective-C class identities and pointer-sized data symbols:

```sh
python3 scripts/audit_guest_compatibility.py Guest.app \
  --shim-root ios/MosaicAOT/.build/sym/Debug-iphoneos \
  --output /tmp/mosaic-compatibility.json
python3 tools/shimgen/shimgen.py \
  --diff /tmp/mosaic-compatibility.json \
  --out-dir ios/MosaicAOT/.build/generated-shims
```

The output is split by provider shim. `UNRESOLVED.md` contains functions,
Swift metadata, and other entries that need a typed implementation. It is
unsafe to turn those into generic `void*` functions: the loader would pass,
but the first call could use the wrong register or structure ABI and crash the
guest.

For a device build, set `MOSAIC_GUEST_APP` to a local copy of the guest bundle
before invoking `scripts/build_mobile_host.sh`. The script runs the audit and
adds the generated sources to the appropriate AOT targets automatically:

```sh
MOSAIC_GUEST_APP="/Applications/FreeCAD.app" scripts/build_mobile_host.sh
```

Without that variable, the normal build keeps the generated source references
optional and uses the maintained common compatibility surface.
