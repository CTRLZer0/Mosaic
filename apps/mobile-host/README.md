# Mosaic Mobile Host

`apps/mobile-host` contains the iOS/iPadOS host application. Source files are organized by feature ownership rather than by language or file type so related headers, implementations, and Objective-C categories stay together.

## Layout

- `accounts/` — account services, providers, and account UI.
- `app/` — application bootstrap and onboarding.
- `compatibility/` — compatibility diagnostics, resource synchronization, and Qt QPA staging.
- `config/` — app plist template and host entitlements.
- `device-lab/` — Device Lab bridge, service, models integration, and settings surface.
- `diagnostics/` — diagnostics and performance instrumentation/UI.
- `library/` — installed-app library and app detail presentation.
- `logging/` — log collection, filtering, and log presentation.
- `runtime/` — host runtime services.
  - `execution/` — guest preparation, launch validation, local execution, and embedded-exit handling.
  - `input/` — guest input transport and routing.
  - `runner/` — isolated runner transport, execution, slots, and resource management.
  - `signing/` — Mach-O inspection/patching, certificates, and signing.
- `settings/` — shared Settings navigation and individual settings surfaces.
- `sources/` — catalog/source management shared by onboarding and Settings.
- `storage/` — archives, disk images, and the virtual filesystem.
- `store/` — Mosaic Store client and presentation.
- `system/` — built-in system files and terminal surfaces.
- `toolchain/` — runtime/toolchain installation and refresh coordination.
- `ui/` — experience-specific presentation code.
  - `common/` — shared UI such as the activity center and command palette.
  - `desktop/` — desktop/window/workspace experience.
  - `guest/` — guest console and guest rendering surface.
  - `home/` — home grid and shortcut routing.
  - `phone/` — phone-specific experience and home/files surfaces.

## Placement rules

1. Keep a component's `.h`, `.m`/`.mm`, Swift implementation, and Objective-C categories in the same feature directory whenever they share ownership.
2. Prefer feature ownership over generic folders such as `controllers/`, `headers/`, or `sources/`.
3. Put cross-feature UI in `ui/common` only when it is genuinely shared; otherwise keep it with the owning feature.
4. New runtime code should go into the narrowest `runtime/*` subsystem rather than directly into `runtime/` unless it is a top-level runtime service.
5. Update `CMakeLists.txt` and any repository contract/build scripts when a source path changes.

The root of this directory should remain limited to build/navigation files, resources, and feature directories.