# Xcode 27.3 on Windows — import audit (2026-12-13)

Guest: `com.apple.dt.Xcode` 27.3 (Release Candidate), installed from the `.xip`
with `mosaic-install`. Binaries are ARM64-only; 7 of 310 top-level frameworks
are ARM64e and run through the unsigned-PAC model on x86-64.

## How the numbers were produced

```powershell
mosaic-run --prepare --import-audit xcode-imports.tsv <library>\Applications\Xcode.app
```

`--import-audit` links the closure through the same resolver as `--execute`
(Dynarmic translated bridge plus the Win32 providers), records every
unresolved strong import as `image, library, ordinal, symbol`, binds it to 0
and stops before any guest memory is installed or guest code runs. A plain
`--prepare` has no translated bridge on Windows and reports every
host-provided symbol as missing, so it must not be used for this.

Scope: the statically linked first layer only (main executable,
`DVTSystemPrerequisites`, `DVTSystemPrerequisitesUI`). Most of Xcode's
frameworks and IDE plug-ins load dynamically later and are not covered yet.

## Result: 946 unresolved strong imports

| Provider | Missing | Kind |
|---|---:|---|
| SwiftUI | 428 | Swift ABI |
| libswiftCore | 322 | Swift runtime: 164 mangled + `swift_*` entry points and `_SwiftObject` |
| Foundation | 49 | 36 Swift overlay (`PropertyListDecoder`, …) + 13 data/functions |
| libSystem | 47 | libdispatch, os_log, XPC, Blocks runtime, a few POSIX calls |
| libswift_Concurrency | 15 | Swift runtime |
| libobjc | 14 | ARC/weak entry points, `objc_opt_*`, `__objc_personality_v0` |
| libswiftDispatch | 12 | Swift overlay |
| Combine | 12 | Swift ABI |
| AppKit | 10 | `NSViewController`, `NSWindowController`, `NSSavePanel`, `NSRunningApplication`, 2 constants |
| libswiftos | 8 | Swift overlay |
| PackageKit (private) | 7 | `PKInstallClient`, `PKPackage`, … |
| CoreFoundation | 7 | run-loop modes, empty collection singletons, `_CFBundleCreateUnique` |
| libswiftObservation | 6 | Swift runtime |
| Security | 6 | `Authorization*` |
| UniformTypeIdentifiers | 1 | `UTTypeRTF` |
| other Swift overlays | 2 | |

By kind: 674 Swift, 246 C/data, 26 Objective-C classes.

## Work queue, by subsystem

1. **Swift runtime as guest code.** No Swift runtime exists for Darwin ARM64
   guests on Windows. The open-source Swift runtime (`libswiftCore`,
   `_Concurrency`, `Observation`, `Dispatch` overlay; Apache-2.0) can be built
   for `arm64-apple-macos` on the development Mac and loaded as guest dylibs
   through `--darwin-runtime-root`. This removes roughly 360 imports and is a
   prerequisite for everything Swift below.
2. **Swift Foundation overlay.** `swift-foundation` (Apache-2.0) supplies
   `PropertyListDecoder` and the other overlay symbols, also as guest code.
3. **C/ObjC gaps in existing Win32 providers.** About 100 imports across
   libSystem (dispatch, os_log, XPC client calls, Blocks), libobjc (ARC/weak
   helpers), CoreFoundation/Foundation constants, AppKit controllers,
   Security `Authorization*` and `UTTypeRTF`. These fit the existing
   providers; data constants should use real Apple values per AGENTS.md.
4. **SwiftUI (428) and Combine (12).** No open-source implementation and no
   native SwiftUI on Windows. This needs a Mosaic SwiftUI ABI layer and is by
   far the largest item; `DVTSystemPrerequisitesUI` alone accounts for most of
   it.
5. **PackageKit (private).** Used for system-prerequisite installation;
   a conservative fallback that reports "not installed" is likely acceptable.
6. **Dynamic closure.** After the first layer links, audit the frameworks Xcode
   loads at run time (the iPad planner map recorded 625 images).

Raw data: `_runtime-fixtures/xcode-27.3-windows-imports.tsv` (git-ignored).
