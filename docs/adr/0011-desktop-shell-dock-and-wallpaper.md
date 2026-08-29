# ADR 0011 — Desktop shell, application dock, minimization, and wallpaper

**Status:** Accepted  
**Date:** 2026-08-28

## Context

Mosaic is evolving from a single foreground iPad application surface into a compatibility
runtime that can present multiple macOS applications and windows at once. Treating the mobile
host as a conventional navigation stack would make the UI fight the runtime architecture:
application lifecycle, guest windows and persistent desktop state would become coupled to UIKit
view-controller presentation.

The mobile host therefore needs a desktop-oriented shell that remains a presenter rather than a
second source of application/window truth.

## Decision

### 1. The desktop shell is the primary iPadOS surface

`MosaicDesktopController` becomes the root mobile presentation surface. It owns only desktop
chrome:

- wallpaper presentation;
- a lightweight desktop/menu bar;
- the application dock;
- presentation of the existing application library as a desktop window;
- edge gestures and appearance preferences.

The existing `MosaicGridController` is retained as the application-library/launch component and
is hosted inside the desktop shell. Launch planning, import, Store integration and AOT policy are
not duplicated in the shell.

### 2. The dock is a presentation of application identity and lifecycle state

The dock can be positioned on the left, right or bottom edge. Left and right are the preferred
iPad modes because they avoid competing with the system Home gesture; bottom remains available
for users who prefer a macOS-like layout.

The dock supports two layout policies:

- **Overlay** — floats above the desktop without changing guest/window geometry.
- **Pinned** — reserves space in the desktop working area while visible.

Auto-hide is optional. When enabled, the dock is revealed by a system edge-pan gesture on its
configured edge and can be dismissed by moving it outward or touching the empty desktop.

The dock does not own process state. It accepts presentation states such as running, minimized
and suspended from the runtime/session coordinator. The current library-backed implementation is
a migration surface until the AOT runner is fully wired to `ApplicationSessionManager`.

### 3. Minimize is not suspend

`WorkspaceManager` exposes `SessionPresentationState::Minimized` independently from `Frozen`.

- **Minimized:** guest execution may continue; its windows are hidden and restorable.
- **Suspended/Frozen:** execution is paused by the lifecycle backend and live presentation is
  removed from focus/input.
- **Hibernated:** restoration state is persisted and live execution resources may be released.

This distinction prevents a cheap UI operation from accidentally becoming a process-management
operation.

### 4. Wallpaper is persistent desktop state

`MOSAICDesktopAppearance` owns wallpaper and dock preferences. UIKit presenters observe one
appearance-change notification rather than persisting independent settings.

Custom wallpapers are imported through the document picker, copied into Mosaic-owned
Application Support storage and normalized before persistence:

- input is capped at 128 MiB;
- decoded dimensions must be finite and non-zero;
- the longest side is reduced to at most 4096 pixels;
- the persisted desktop surface is an opaque JPEG;
- optional blur and dimming are presenter effects and do not modify the source selected by the
  user.

The initial implementation uses one global desktop wallpaper. The storage/API boundary allows a
future workspace identifier to select per-space wallpapers without changing the renderer.

### 5. Stable app routes are reused everywhere

Dock activation uses the same stable form already used by Home Screen shortcuts:

```text
mosaic://launch/<library-entry-id>
```

The dock therefore does not store bundle paths or provider-specific details and cannot bypass
normal compatibility/AOT launch policy.

### 6. Fullscreen app switching is a desktop gesture

`MosaicFullscreenGestureCoordinator` owns a three-finger horizontal pan recognizer attached to
the desktop root. The gesture is deliberately independent from guest input translation and only
considers visible guest `MosaicDesktopWindowView` instances that are already in the `zoomed`
fullscreen presentation state.

Behavior:

- three fingers dragged left reveal the next fullscreen guest application;
- three fingers dragged right reveal the previous fullscreen guest application;
- the transition follows the fingers interactively and commits only after a distance or velocity
  threshold; otherwise both windows return to their original position;
- application order follows the stable Mosaic library order and wraps at either end;
- the Library window and ordinary non-fullscreen guest windows are excluded;
- if a future guest owns multiple fullscreen windows, only its topmost fullscreen window
  participates in app-level switching;
- recognized switching cancels any provisional guest touch stream so the guest receives a clean
  cancellation/mouse-up instead of being left with a synthetic pressed button;
- VoiceOver and Switch Control disable the custom three-finger recognizer so Mosaic does not
  compete with accessibility gestures;
- Mosaic registers the three-finger conflict with Accessibility Zoom through
  `UIAccessibilityRegisterGestureConflictWithZoom()`, allowing iOS to warn the user and preserve
  their choice when system Zoom is enabled;
- Reduce Motion removes the sliding animation while preserving the switch operation.

This coordinator changes presentation/focus only. It does not launch, suspend, resume or
terminate applications and therefore cannot bypass runner-slot isolation or lifecycle policy.

## Consequences

- Mosaic opens as a desktop-like environment instead of an iPad-style application library.
- The library can be minimized and restored from the dock while remaining the same existing
  controller internally.
- UI layout can be replaced independently from runtime window/lifecycle behavior.
- Dock status indicators have an explicit place to consume running/minimized/suspended state as
  the AOT session backend is connected.
- Wallpaper storage is bounded and owned by Mosaic, avoiding long-lived security-scoped file
  references and unnecessarily large decoded images.
- Fullscreen applications can be paged without exposing a second guest-input protocol or making
  the gesture coordinator an owner of runtime state.
- Future Stage Manager/external-display presenters can reuse the same appearance and workspace
  state rather than duplicating settings.
