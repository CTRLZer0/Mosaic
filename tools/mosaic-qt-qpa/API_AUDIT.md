# Mosaic Qt QPA API audit — Qt 6.5 through 6.11

This audit records the private/public Qt surface used by `MosaicQtQPA.mm` and
`MosaicQtInputPump.mm`. It is intentionally **not** an ABI compatibility claim:
every facade is still compiled against, selected for, and packaged by exact Qt
minor family.

## Audited range

- Qt 6.5.x
- Qt 6.6.x
- Qt 6.7.x
- Qt 6.8.x
- Qt 6.9.x
- Qt 6.10.x
- Qt 6.11 development family

The endpoints were compared against Qt's own `qtbase` headers, with the
intermediate families checked for the same touched interfaces. A real native
build remains mandatory because private-header source review cannot prove that
the selected SDK exports the same private CMake targets or that Objective-C++
template instantiation still succeeds.

## QPlatformIntegration

The QPA uses the stable virtual surface for platform-window, backing-store,
offscreen-surface, OpenGL-context, event-dispatcher, font-database, clipboard,
input-context, services, theme and style-hint creation.

Qt 6.11 adds newer capabilities and guards the deprecated `RasterGLSurface`
enumerator. Mosaic deliberately defines `QT_DISABLE_DEPRECATED_UP_TO=0x000000`
for this common Qt 6 implementation so that the legacy capability remains
source-visible through 6.11. The binary is still exact-minor and never reused
across Qt families.

## QPlatformWindow

The methods overridden by Mosaic are present across 6.5–6.11:

- `setGeometry` / `geometry`
- `setVisible`
- `setWindowState`
- `winId`
- `close`
- `raise` / `lower`
- `isExposed` / `isActive`
- `mapToGlobal` / `mapFromGlobal`
- `requestActivateWindow`
- `devicePixelRatio`
- `requestUpdate`

Mosaic now maintains an explicit top-level stacking list. Geometry, visibility,
activation, raise/lower and destruction emit window metadata independently of
backing-store repaint, while each raster flush carries its own `QWindow`
identity and IOSurface.

## QPlatformBackingStore

`paintDevice`, `resize(const QSize &, const QRegion &)` and
`flush(QWindow *, const QRegion &, const QPoint &)` remain the required surface.
The `QWindow *` passed to `flush` is no longer discarded: it is the presentation
identity used by the host compositor.

The backing image is `QImage::Format_ARGB32_Premultiplied` and the IOSurface is
published as BGRA, matching the host `MTLPixelFormatBGRA8Unorm` texture instead
of relying on an accidental RGBA/BGRA interpretation.

## QPlatformOpenGLContext

The overridden surface is unchanged at the audited endpoints:

- `format`
- `swapBuffers`
- `defaultFramebufferObject`
- `makeCurrent`
- `doneCurrent`
- `isSharing`
- `isValid`
- `getProcAddress`

The native context remains provided by Mosaic's AppKit/OpenGL compatibility
layer and is resolved dynamically inside the runner.

## QPlatformInputContext and QWindowSystemInterface

The input-panel virtuals and their change emitters remain available across the
range. Mouse, wheel, extended-key, geometry, expose, focus, window-state,
screen and application-state delivery used by Mosaic remain part of
`QWindowSystemInterface`.

Pointer coordinates are now treated as screen-space coordinates. The input
pump hit-tests visible top-level windows and keeps pointer capture for drags, so
multi-window presentation and input use the same coordinate model.

## QPlatformTheme

`Qt::ColorScheme`/`colorScheme()` is present at the 6.5 floor. Newer Qt versions
extend theme behavior without invalidating Mosaic's palette/font/color-scheme
overrides.

## CoreText font database

`QCoreTextFontDatabaseEngineFactory<T>` remains available at both ends of the
audited range. Newer Qt moves internal fallback logic to
`QFontDatabasePrivate::ExtendedScript` and adds font capability virtuals to the
base implementation; those changes are implemented by Qt's CoreText database
and do not change Mosaic's factory construction.

## CoreFoundation event dispatcher

`QEventDispatcherCoreFoundation` remains the native CoreFoundation dispatcher
used by the QPA. The local private-header redirect exists only to normalize the
installed private-header path; it does not emulate the class ABI.

## Build policy

`abi_families.json`, CMake, the build matrix, mobile packaging and runtime
staging enumerate the same supported family interval: **6.5 through 6.11**.
Unknown minors fail closed.

A macOS/Xcode smoke job builds Qt 6.8.3 with the Xcode generator and invokes
`xcodebuild` directly for `qmosaic`, then verifies an arm64 Mach-O plugin with
`file`, `lipo` and `otool`. This is the minimum native-build gate; additional
exact-minor SDKs can be supplied to `build_matrix.py` without changing the QPA
source contract.

## Completion gate

Qt support is not considered complete from this audit alone. The remaining
runtime acceptance gate is a signed iOS/iPadOS host build containing the exact
FreeCAD Qt facade, followed by a physical-device FreeCAD launch that reaches
and exercises the QPA UI, including a secondary window/dialog and input.
