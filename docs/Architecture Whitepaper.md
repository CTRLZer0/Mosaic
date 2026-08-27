# Mosaic — Architecture Whitepaper

The complete whitepaper defines **Mosaic** as a *macOS Application Compatibility Runtime for iOS and iPadOS*.

The current scope includes:

- a custom Mach-O loader;
- ARM64 and ARM64e support;
- framework routing;
- native Darwin forwarding;
- native Objective-C runtime integration;
- native Foundation plus compatibility overlays;
- an AppKit compatibility layer;
- the Mosaic Window Server;
- NIB/storyboard compatibility;
- a virtual filesystem;
- a virtual process manager;
- XPC;
- LaunchServices / NSWorkspace;
- input, clipboard, and drag-and-drop support;
- native Metal (the default graphics backend on iOS/iPadOS);
- CoreGraphics / QuartzCore;
- ANGLE (OpenGL ES-to-Metal compatibility path);
- MoltenVK (optional Vulkan-to-Metal path for Vulkan-native applications);
- audio/video support;
- Swift runtime support;
- an x86_64/DBT backend;
- a compatibility database;
- automated macOS ↔ iOS API diffing;
- automated shim generation;
- differential testing between macOS and Mosaic;
- dependency provenance and licensing tracking;
- parallel workstreams without reducing project scope.

The central architectural principle is:

> **Forward what already exists, translate what differs, and reimplement only what is missing.**

Mosaic should not become a miniature macOS. It should take advantage of the fact that iPadOS and iOS already provide Darwin, Mach, ARM64, libSystem, Objective-C, Foundation, CoreFoundation, CoreGraphics, QuartzCore, Metal, and a large portion of the networking and multimedia stack.

Mosaic-specific development should therefore focus primarily on the **loader, routing, AppKit compatibility, desktop services, and compatibility tooling**, while reusing existing host functionality wherever technically and legally possible.

## Graphics backend policy

Metal is the preferred backend. It is the API exposed directly by Apple GPUs
and is the path with the least translation overhead. OpenGL guests such as
MemDBG should use an OpenGL-to-Metal layer (ANGLE when bundled and validated),
with the current OpenGL ES surface retained as a fallback for bring-up. Vulkan
is supported as an opt-in compatibility backend through MoltenVK: it is useful
for games that already depend on Vulkan, but adding it does not improve an
OpenGL application and introduces a second translation layer. Backend choice
is therefore a compatibility/profile decision, not a global switch.

The complete technical whitepaper is maintained in Markdown alongside the rest of the project documentation.
