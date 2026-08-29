# ADR 0015 — External display controller mode

Status: Accepted

## Context

Mosaic's iPhone shell is intentionally phone-first, while the iPad shell already models a desktop workspace. A connected monitor creates enough space for the desktop presentation even when the built-in device is an iPhone. Mirroring the phone UI would waste that space and would make desktop guest input awkward.

UIKit provides a noninteractive external-display scene specifically for experiences where the built-in device remains the controller. On newer systems this surface is registered through a scene accessory; earlier scene-based systems connect the external-display role from the application scene manifest.

## Decision

Mosaic presents a dedicated `MosaicDesktopExperienceController` on a `UIWindowSceneSessionRoleExternalDisplayNonInteractive` scene and keeps the iPhone as the interactive controller.

The phone controller surface provides:

- a low-frequency live preview of the external desktop;
- an application launcher backed by the normal Mosaic library;
- a normalized relative trackpad;
- one-finger primary click and two-finger secondary click;
- two-finger scrolling;
- explicit left/right hold buttons for drag operations;
- software-keyboard text input routed through the guest input protocol.

The external scene never owns process lifecycle. It is another presenter over the same runtime/session policy.

## Scene compatibility

`MosaicExternalDisplayCoordinator` supports both scene models:

- systems that connect the noninteractive external-display scene from `Info.plist`;
- systems exposing `UISceneAccessory`, registered dynamically so the source still builds with SDKs that predate that API.

Deprecated `UIScreenDidConnectNotification` / `UIScreenDidDisconnectNotification` routing is not used.

## Input architecture

Phone input is not converted into synthetic UIKit touches on the external window. `MosaicGuestConsoleController` exposes normalized remote-input entry points that feed the same mouse/scroll/key serialization path already used by local touch, pointer and keyboard input.

`MosaicRemoteInputRouter` holds only a weak reference to the current guest controller. It cannot keep a guest alive or become a lifecycle owner.

## Isolation invariant

A second presentation scene must not imply a second safe guest. While the AOT runner still uses legacy shared identity/app-group transport, `MosaicDesktopGuestLaunchCoordinator` enforces a global single-guest gate in addition to presenter-local checks. It rechecks the gate after asynchronous AOT preparation to close the race between two scenes preparing applications concurrently.

When generation-bound runner slots become end-to-end operational, the remote-input router will need explicit focus/slot ownership instead of relying on the current single-live-guest invariant.

## Performance

Pointer, click, scroll and keyboard events reuse the existing guest input channel and add no framebuffer copy. The phone preview is presentation-only, downscaled and refreshed at low frequency while the controller UI is visible; it is not part of the guest rendering hot path.

## Consequences

- An iPhone can act as a controller while Mosaic renders a desktop-oriented workspace on a monitor or TV.
- Guest isolation remains no weaker than single-screen operation.
- The external desktop and phone shell can evolve independently.
- A future isolated multi-runner implementation can add guest selection/focus routing without replacing the external-display architecture.
