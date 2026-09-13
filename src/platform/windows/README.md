# Windows host implementation

Status: **active**.

Windows is an active Mosaic host used to validate the same host-neutral runtime architecture as iOS/iPadOS. This directory owns facilities whose implementation genuinely depends on Win32/NT; it must not become a second home for Darwin guest semantics.

Current host facilities include:

- `graphics/` — Win32/WGL/OpenGL backend discovery and native context creation;
- `windowing/` — HWND-backed presentation used by the AppKit host presenter.

Guest-facing Darwin framework semantics remain in their owning modules. For example, Windows implementations of Security/CoreText/ImageIO/libSystem compatibility live in `src/runtime/src/windows/`, while AppKit guest behavior lives in `src/appkit/src/windows/`.

## Boundary rules

- Win32/NT APIs should be confined to Windows host adapters wherever practical.
- Guest-visible behavior must be expressed through Mosaic contracts rather than leaking HWND, HANDLE, WGL, SEH or NT details into guest-facing interfaces.
- Unsupported host capabilities must fail explicitly instead of reporting synthetic success.
- Windows-specific code must not introduce application-specific FreeCAD/Qt fixes.
- A new host should be able to reuse the same guest-facing runtime without copying Windows compatibility providers.

Future Windows host work includes process/thread integration, exception translation, filesystem backing, IPC, input/clipboard/display, graphics presentation, audio and packaging.
