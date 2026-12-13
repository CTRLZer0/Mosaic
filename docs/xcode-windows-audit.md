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

## Result: 841 unresolved strong imports — all Swift

| Batch | Remaining |
|---|---:|
| Baseline (2026-12-13) | 946 |
| Phase B: libobjc ARC/weak, Foundation/CoreFoundation data, libSystem, AppKit classes | 864 |
| Phase B: Security `Authorization*`, `UTTypeRTF`, `__os_log_*_impl`, run-loop mode; Phase C: PackageKit | 841 |

The remaining rows are entirely Swift runtime, Swift overlays and SwiftUI:

| Provider | Missing | Kind |
|---|---:|---|
| SwiftUI | 428 | Swift ABI |
| libswiftCore | 322 | Swift runtime: 164 mangled + `swift_*` entry points and `_SwiftObject` |
| Foundation | 36 | Swift Foundation overlay (`URL`, `Data`, `PropertyListDecoder`, …) |
| libswift_Concurrency | 15 | Swift runtime |
| Combine | 12 | Swift ABI |
| libswiftDispatch | 12 | Swift overlay |
| libswiftos | 8 | Swift overlay |
| libswiftObservation | 6 | Swift runtime |
| libswiftCoreFoundation | 1 | Swift overlay |
| libswiftObjectiveC | 1 | Swift overlay |

By kind: 674 Swift-mangled symbols, 155 Swift runtime entry points/data
(`_swift_*`, `__swiftEmptyArrayStorage`, …) and 12
`_OBJC_CLASS_$__TtCs12_SwiftObject` class/metaclass imports.

**Non-Swift surface is at 0.** libSystem, libobjc, CoreFoundation, Foundation
data, AppKit, Security, UniformTypeIdentifiers and PackageKit contribute no
entries.

## Closed since the baseline

Everything below is provided by the existing Win32 providers; no
Xcode-specific branches were added.

| Subsystem | Symbols | Where |
|---|---|---|
| libobjc | `objc_allocWithZone`, `objc_storeStrong/Weak`, `objc_loadWeakRetained`, `objc_destroyWeak`, `objc_opt_new/self/isKindOfClass`, `objc_retainAutoreleaseReturnValue`, `objc_setProperty_nonatomic_copy`, `objc_unsafeClaimAutoreleasedReturnValue`, `__objc_personality_v0` | `Win32LibObjCProvider.cpp` → real libobjc2 exports through `LibObjC2RuntimeBridge.cpp` |
| libSystem | libdispatch (`dispatch_async/sync/once`, groups, queues, `OS_dispatch_queue`), os_log including `__os_log_*_impl`, XPC client calls, Blocks runtime, `_Unwind_Resume` | `Win32LibSystemProvider.cpp` |
| CoreFoundation / Foundation | run-loop modes, empty collection singletons, `kCFBundleShortVersionStringKey`, `_CFBundleCreateUnique`, `NSCocoaErrorDomain`, localized-error keys, `NSFileImmutable`, `NSStringFromClass` | `Win32CoreFoundationRuntime.cpp`, `Win32FoundationRuntime.cpp` |
| AppKit | `NSViewController`, `NSWindowController`, `NSSavePanel`, `NSRunningApplication`, `_NSImageNameApplicationIcon`, `_NSModalPanelRunLoopMode` | `Win32AppKitRuntime.cpp`, `ApplicationRuntime.cpp` |
| Security | `AuthorizationCreate/Free/CopyRights/MakeExternalForm/RightGet/RightSet` | `Win32SecurityProvider.cpp` (fail-closed rights) |
| UTType | `UTTypeRTF` | `Win32UniformTypeIdentifiersProvider.cpp` |
| PackageKit | 5 model classes + `PKInstallErrorDomain` | `Win32PackageKitProvider.cpp` (conservative fallback) |

## Work queue, by subsystem

1. **Swift runtime as guest code (blocked on user approval).** No Swift
   runtime exists for Darwin ARM64 guests on Windows. The open-source Swift
   runtime (`libswiftCore`, `_Concurrency`, `Observation`, Dispatch/os
   overlays; Apache-2.0) can be loaded as guest dylibs through
   `--darwin-runtime-root`. Xcode ships only an x86_64 Swift 5.0 runtime, so a
   Swift 6.4.x arm64 runtime must be obtained externally. This removes roughly
   360 imports and is a prerequisite for everything Swift below.

   Routing was verified offline with a synthetic arm64 stub
   (`clang --target=arm64-apple-macos13 -dynamiclib -nostdlib`): when
   `<root>/usr/lib/swift/libswiftCore.dylib` exists, the audit loads it as a
   third guest image and resolves its exports before any router host-forward
   (`841 → 764` rows, exactly the 77 stub exports).
2. **Swift Foundation overlay.** `swift-foundation` (Apache-2.0) supplies
   `PropertyListDecoder`, `URL`, `Data` and the other 36 overlay symbols, also
   as guest code.
3. **SwiftUI (428) and Combine (12).** No open-source implementation and no
   native SwiftUI on Windows. This needs a Mosaic SwiftUI ABI layer and is by
   far the largest item; `DVTSystemPrerequisitesUI` alone accounts for most of
   it.
4. **Dynamic closure.** After the first layer links, audit the frameworks Xcode
   loads at run time (the iPad planner map recorded 625 images).

Raw data: `_runtime-fixtures/xcode-27.3-windows-imports.tsv` (git-ignored).
