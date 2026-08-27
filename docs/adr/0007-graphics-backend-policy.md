# ADR 0007: Metal-first graphics backend policy

## Status

Accepted

## Context

iOS/iPadOS exposes a native Metal device but does not provide the macOS
OpenGL stack. Mosaic currently presents OpenGL guests through an OpenGL ES
compatibility surface and streams the framebuffer to UIKit. ANGLE and MoltenVK
are available as vendored dependencies, but neither should become a mandatory
runtime dependency for every guest.

## Decision

1. Native Metal is the default backend for Mosaic-owned rendering and surface
   composition.
2. OpenGL guests select ANGLE-to-Metal when the corresponding compatibility
   image is present and validated. The EAGL-backed surface remains a bounded
   fallback for bring-up and older profiles.
3. MoltenVK is opt-in and selected only for a guest whose dependency/profile
   declares Vulkan. It translates Vulkan to Metal; it is not a faster path for
   an OpenGL guest.
4. Backend selection is represented in the compatibility/execution plan so a
   frontend cannot silently force a backend that the guest does not support.
5. No private Metal API or executable-memory entitlement is implied by this
   policy. All code remains AOT/native and uses public iOS frameworks.

## Consequences

MemDBG can remain on the current OpenGL compatibility path while its frame
transport moves toward a Metal surface. Games using Vulkan can be supported by
bundling a signed MoltenVK build later, without paying that size and startup
cost for every application. ANGLE/MoltenVK integration requires per-device
feature validation and must remain behind explicit availability checks.
