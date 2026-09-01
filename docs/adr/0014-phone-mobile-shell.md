# ADR 0014 — Dedicated iPhone mobile shell

Status: Accepted

## Context

Mosaic shares one runtime, VFS, compatibility layer, launch planner and security model across iPadOS and iOS. Reusing the iPad desktop presenter on iPhone would force desktop windows, sidebars and a large Dock into a compact touch surface and would mix device-specific conditions into runtime code.

## Decision

Mosaic uses separate presentation shells selected at scene creation:

- iPad: `MosaicDesktopExperienceController`
- iPhone: `MosaicPhoneExperienceController`, layered above `MosaicPhoneController`

Both conform to `MosaicMobileHostController`, so imports, automation and `mosaic://launch/<entry-id>` routing are presentation-neutral. `MosaicPhoneController` owns the compact shell/lifecycle presentation; the experience subclass owns snapshot-backed switching and other visual orchestration without moving runtime policy into the UI layer.

The iPhone shell is organized around four concepts:

1. **Home** — wallpaper-backed application grid with phone-specific persistent membership. New imports appear automatically until explicitly removed. iPad Desktop placement is not mutated by phone Home customization.
2. **System Dock** — Library, Files and Terminal remain permanently reachable. One user-pinned guest application can occupy the fourth compact Dock slot; the pin preference is intentionally shared with the desktop Dock.
3. **Fullscreen Stage** — guest applications and Mosaic system apps are presented as one active surface, not as miniature desktop windows. The stage reserves a bottom navigation region so Mosaic controls never cover application content.
4. **Mosaic navigation pill** — Home and App Switcher remain reachable above the iPhone home-indicator area. Swipe up opens the switcher; horizontal swipes cycle surfaces.

The switcher is surface-oriented and visual. Home, Library, Files and Terminal keep low-frequency presentation snapshots. The active guest uses a direct read-only copy of the current IOSurface when Metal presentation is active, avoiding black/empty previews caused by generic UIKit layer capture. Snapshot work is deliberately outside the live rendering hot path.

Future concurrent guests can be added to the same surface model only after runner-slot isolation is complete. A connected external display also appears as a switcher card and opens the dedicated phone controller surface described by ADR 0015.

## Home customization

`MosaicPhoneHomeStore` owns phone Home membership independently from `MOSAICDesktopLayoutStore`. It tracks both current Home entries and known library entries so explicitly removed applications do not reappear during reconciliation, while genuinely new imports are added automatically.

`MosaicPhoneHomeEditorController` exposes this state through **Settings → Home iPhone**.

## Files and Settings

The iPad Files application keeps its Finder-style sidebar/grid/list presentation. iPhone uses `MosaicPhoneFilesController`, a navigation-stack browser backed by the same `MosaicVirtualFileSystem`. A Locations menu exposes only Mosaic's curated `/Applications`, `/Files`, `/AppData` and `/Shared` mounts. It never gains access to arbitrary iOS filesystem roots.

Settings use a navigation push stack on compact width while retaining split-view detail replacement on iPad.

## Isolation

Presentation differences must never change execution policy. The phone shell does not bypass the current `supportsConcurrentIsolatedGuests` gate. Until the AOT transport is fully slot/generation aware, a second unrelated guest is rejected while Mosaic system surfaces remain available. The global launch coordinator also enforces this gate across multiple scenes so an external display cannot create a second unsafe guest through a separate presenter.

## Orientation

The iPhone host supports portrait and landscape. The iPad desktop shell remains landscape-oriented. Switcher card sizing adapts independently so phone landscape does not reuse portrait minimum heights.

## Consequences

- Runtime and security code remain shared.
- iPhone can evolve independently without `if (phone)` branches throughout the desktop shell.
- System apps can use device-appropriate presentation over one VFS/runtime backend.
- Metal guest previews are sourced from IOSurface rather than relying on compositor screenshots.
- External-display and future multi-guest work build on the same surface abstraction rather than replacing the phone navigation model.
