# Mobile Host Layout

`apps/mobile-host` is organized by responsibility, with Objective-C/Objective-C++ interfaces and implementations kept in mirrored trees.

## Top-level layout

- `include/` — headers grouped by functional area and category.
- `src/` — implementations grouped with the same functional taxonomy as `include/`.
- `config/` — bundle metadata and signing configuration.
- `Resources/` — resources copied into the mobile bundle.
- `CMakeLists.txt` — target definition and explicit source registration.

`MosaicMobile.entitlements` at the root is a compatibility symlink to `config/MosaicMobile.entitlements` for existing packaging/CI consumers. New code must reference the canonical `config/` path; the alias can be removed once those external consumers are migrated.

## Organization rules

1. New headers belong under `include/<area>/<category>/`; do not add headers to the mobile-host root.
2. Implementations belong under the matching `src/<area>/<category>/` path whenever a mirrored header exists.
3. Source-only implementation units still belong in the functional `src/` category that owns their behavior.
4. Keep tightly related categories/extensions together. For example, `MosaicDesktopWindowView` and its windowing categories live under `ui/desktop/windowing`, while runner transport/resource coordination lives under `runtime/runner`.
5. Prefer domain ownership over file type or UI technology when deciding where a component belongs.
6. Add executable sources explicitly to `MOSAIC_MOBILE_HOST_SOURCES`. Merely placing an implementation in `src/` must not silently enable dormant or experimental code.
7. Header directories are discovered recursively by CMake so existing basename imports remain valid while the physical tree stays modular.

The intended result is that a contributor can locate a component from its responsibility first, then find its header and implementation at equivalent paths in `include/` and `src/`.
