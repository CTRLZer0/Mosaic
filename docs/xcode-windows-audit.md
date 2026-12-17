# Xcode 27.3 on Windows — import audit (updated 2026-12-14)

Guest: `com.apple.dt.Xcode` 27.3 (Release Candidate), installed from the `.xip`
with `mosaic-install`. Binaries are ARM64-only; 7 of 310 top-level frameworks
are ARM64e and run through the unsigned-PAC model on x86-64.

## How the numbers were produced

```powershell
# Static launch closure (the layer Xcode's LC_MAIN needs immediately).
mosaic-run --prepare --import-audit <tsv> --darwin-runtime-root _runtime-fixtures\swift-runtime-6.4.4 `
  _runtime-fixtures\mosaic-library\Applications\Xcode.app

# Full closure: additionally plan every Mach-O under Contents/{Frameworks,
# SharedFrameworks,PlugIns} as a closure root.
mosaic-run --prepare --import-audit-all --import-audit <tsv> --darwin-runtime-root _runtime-fixtures\swift-runtime-6.4.4 `
  _runtime-fixtures\mosaic-library\Applications\Xcode.app
```

Both modes link through the same resolver as `--execute` (Dynarmic translated
bridge plus the Win32 providers), record every unresolved strong import as
`image<TAB>library<TAB>ordinal<TAB>symbol<TAB>provider`, bind it to a
non-executable audit address and stop before any guest code runs. The full
closure is planned more than once by one process, so the writer deduplicates:
rows are distinct `(image, symbol)` imports, not log lines.

## Static launch closure: 0 unresolved (2026-12-14)

```
Import audit: 7 guest images, 25421 fixups linked; unresolved imports in <tsv>
```

The file is created but empty: every strong import of the main executable,
`DVTSystemPrerequisites`, `DVTSystemPrerequisitesUI` and their static
dependencies now resolves. Progression:

| Batch | Remaining |
|---|---:|
| Baseline (2026-12-13) | 946 |
| Phase B: libobjc ARC/weak, Foundation/CoreFoundation data, libSystem, AppKit classes | 864 |
| Phase B: Security `Authorization*`, `UTTypeRTF`, `__os_log_*_impl`, run-loop mode; Phase C: PackageKit | 841 |
| libobjc (39), libSystem (642 → 518), C++ ABI/RTTI, `DVTSystemPrerequisitesUI` provider | 145 |
| Swift 5.0 overlay dylibs as guest images + provider re-exports (`ShimDescriptor::reexportedLibraries`) | 145 → 15 |
| Foundation NSString constants, page/memory helpers, `NSLog`, `NSDecimal*` fail-closed traps, private `_CFBundleCopyBundleURLForExecutableURL`, libobjc `class_getInstanceMethod`/`method_exchangeImplementations` | **0** |

The 123 Foundation data constants are real Apple values (swift-corelibs-
foundation `URLResourceKey.swift`, `NSLocale.swift`, `NSCalendar.swift`,
`NSURLError.swift`, `NSError.swift`; KVO keys match GNUstep
`Source/externs.m`). They resolve to ObjC `NSString` objects, not CFStrings,
because the imported type is `NSString *`.

## Full closure: 73,738 unresolved imports, 584 roots, exit 0

Top providers (rows = distinct `(image, symbol)` imports):

| Provider | Missing |
|---|---:|
| `@rpath/MSUI.framework/MSUI` (SwiftUI) | 27,027 |
| `@rpath/MosaicAppKitCompat.framework/MosaicAppKitCompat` | 4,412 |
| `@rpath/MSys.framework/MSys` (libSystem facade) | 4,140 |
| `@rpath/MY.framework/MY` (Foundation) | 4,109 |
| `Combine` | 3,203 |
| `@rpath/Ganache.framework/Versions/A/Ganache` | 2,588 |
| `@rpath/XCSourceControl.framework/Versions/A/XCSourceControl` | 1,887 |
| `CoreDevice` | 1,305 |
| `@rpath/DTGanache.framework/Versions/A/DTGanache` | 1,193 |
| `/usr/lib/libc++.1.dylib` | 1,080 |
| `RealityFoundation` | 1,026 |
| `@rpath/SWBCore.framework/Versions/A/SWBCore` | 859 |

`Ganache`/`XCSourceControl`/`SWBCore` are Xcode's own plugin frameworks: the
planner routes them to their own install names, which means the guest image is
not part of the planned library set. That is a routing observation for Phase F,
not a missing host implementation.

## First execution: where the IDE stops

`--execute` now reaches Xcode's `LC_MAIN`. Classification: **missing symbol in a
dynamically loaded guest image** (not a host crash, planner failure or guest
crash after entry). The process then faults (`0xC0000005`) in Xcode's own
"Error loading required libraries" path, after the missing symbol was reported.

```
libSystem: dlopen(@rpath/Frameworks/libIDEApplicationLoader.dylib) failed:
ARM64 DBT host/compatibility import requires a typed bridge:
_$s10Foundation3URLV13DirectoryHintO13inferFromPathyA2EmFWC
(imported by ...\Contents\SharedFrameworks\DebugSymbolsDT.framework\Versions\A\DebugSymbolsDT)
```
Xcode's main executable is a thin launcher: `libIDEApplicationLoader.dylib`
links AppKit, `DVTFoundation`, `DVTUserInterfaceKit` and `IDEKit`. The audit
already planned all of them as Phase F roots, so this is not an engine gap.
Chained fixups have no lazy path — `mach_o/ChainedFixups.cpp` in dyld contains
the bind enumeration (`forEachBindTarget`) and zero occurrences of "lazy" — so
every strong import of every loaded image must bind before the load returns.

### The first image in the way is small

`DebugSymbolsDT` is down from 46 to 6 unresolved imports:

| Subsystem | Count | Symbols |
|---|---:|---|
| Swift `URL` (`MY`) | 4 | `URL.appending(path:directoryHint:)`, `URL.appending(components:directoryHint:)`, `URL.DirectoryHint` metadata accessor, `inferFromPath` case constructor |
| POSIX (`MSys`) | 2 | `glob`, `globfree` |

The Spotlight and POSIX gaps that blocked this image are now covered by the
Win32 providers (see `Closed since the baseline`). The Swift symbols are not
exported by the Swift 5.0 back-deployment overlay that ships in Xcode's
toolchain, and the bundle contains no Swift 6.x Foundation overlay or dyld
cache. They are genuine Swift metadata/ABI surface: a C stand-in would have to
synthesize a nominal type descriptor and the `URL` struct layout, which the
audit-first rule forbids.

### Behind it, the IDE frameworks

| Image | Distinct unresolved imports |
|---|---:|
| `IDEKit` | 1,820 |
| `DVTUserInterfaceKit` | 1,155 |
| `DVTFoundation` | 830 |

(The sets overlap; a symbol imported by two of these images is one fixup each.)

`IDEKit` alone breaks down as 1,081 SwiftUI symbols, 203 nominal type
descriptors, 139 conformance descriptors, 91 metadata accessors and 21 class
descriptors, plus Foundation/Combine/TipKit/os overlay symbols. **Swift type
metadata cannot be trapped**: a placeholder value corrupts the guest instead of
failing closed, so a loader-level trap (Phase E step 1) can only cover imported
functions.

## Options for the Swift metadata surface

1. **Generated framework skeleton.** For each absent Swift framework
   (SwiftUI, Combine, TipKit, os) emit nominal/property/conformance descriptors
   and metadata accessors, and let the real Swift runtime build metadata from
   them. Loads the IDE, but synthesized layouts are wrong wherever a type is
   actually used; conformance witness tables become trap tables. High risk,
   bounded by per-type validation.
2. **Controlled vehicle first.** No SwiftUI guest fixture exists in
   `_runtime-fixtures` (both hello apps are AppKit). Build a minimal SwiftUI
   guest whose expected behaviour is known, implement the metadata layer against
   it, then scale to Xcode. Slower to Xcode, but every step is verifiable.
3. **Keep reducing the audited surface without SwiftUI** (POSIX layer, Spotlight,
   LaunchServices, AppKit compat). Necessary regardless of how (1) or (2) end,
   and it is what the first dynamic blocker actually asks for.

Recommended order: 3 → 2 → 1.

## Work queue, by subsystem

1. **POSIX layer for Win32 guests (MSys, 4,140).** The file, directory, identity,
   process, string and condition-wait surface is implemented (`open`/`read`/`lseek`,
   `stat`/`lstat`/`fstat`, `opendir`/`readdir`/`closedir`, `getgid`,
   `seteuid`/`setegid`, `strerror`, `dup2`, `pipe`, fail-closed `fork`/`execl`,
   `asl_vlog`, `strlcpy`, `strsep`, `strcasestr`, `time`,
   `pthread_cond_timedwait`). Deferred: `glob`/`globfree` (host pathname
   expansion).
2. **Spotlight metadata (MJ).** Closed for the launch layer: `MDItemCopyAttribute(s)`
   and the bulk SPI answer `NULL`, queries execute against the empty
   (indexing-disabled) store with zero results, and data slots use the real
   `kMDItemPath` attribute CFString plus NULL slots for unpublished keys.
3. **LaunchServices / UTType / Carbon (MJ, 239 app-wide).** Remaining rows are
   dominated by `kUTTagClass*`/`kUTType*` data, `UTTypeCreatePreferredIdentifierForTag`,
   `UTTypeConformsTo`, `UTTypeCopyPreferredTagWithClass`, `LSApplicationRecord`/
   `LSApplicationWorkspace` classes and private `_LS*` calls, plus the deprecated
   `FSEventStreamScheduleWithRunLoop`/`UnscheduleFromRunLoop` pair and Carbon
   `AESendMessage`. `LSCopy*` can answer from the installed application set.
4. **Swift overlays.** The Swift 5.0 back-deployment overlays cover the launch
   layer; the 4 `DebugSymbolsDT` symbols (`URL.appending(path:directoryHint:)`,
   `URL.appending(components:directoryHint:)`, `URL.DirectoryHint` metadata and
   `inferFromPath`) exist only in a Swift 6.x Foundation overlay, which is not
   in the Xcode bundle (only `swift-5.0` and a `swift-6.2` Span shim are).
   Gate: an arm64 Swift 6.x overlay build or dyld-cache extraction.
5. **SwiftUI / Combine metadata + surface (MSUI 27,027).** The wall; see the
   options above.
6. **AppKit compatibility (4,412).** Existing `MosaicAppKitCompat`; needed for
   the first window.
7. **Full-closure load view.** The audit is root-oriented; add "what must bind
   before this one image loads" so the next blocker is predicted per image
   instead of discovered from the runtime message.

## Closed since the baseline

Everything below is provided by the existing Win32 providers; no
Xcode-specific branches were added.

| Subsystem | Symbols | Where |
|---|---|---|
| libobjc | `objc_allocWithZone`, `objc_storeStrong/Weak`, `objc_loadWeakRetained`, `objc_destroyWeak`, `objc_opt_new/self/isKindOfClass`, `objc_retainAutoreleaseReturnValue`, `objc_setProperty_nonatomic_copy`, `objc_unsafeClaimAutoreleasedReturnValue`, `__objc_personality_v0`, `class_getInstanceMethod`, `method_exchangeImplementations` | `Win32LibObjCProvider.cpp` → `LibObjC2RuntimeBridge.cpp` |
| libSystem POSIX | `open`, `read`, `lseek`, `stat`, `lstat`, `fstat`, `opendir`, `readdir`, `closedir`, `getgid`, `seteuid`, `setegid`, `strerror`, `dup2`, `pipe`, `pthread_cond_timedwait`, `fork`/`execl` (ENOSYS), `asl_vlog`, `strlcpy`, `strsep`, `strcasestr`, `time` | `Win32LibSystemProvider.cpp`, `Win32GuestSynchronization.cpp` |
| Spotlight (MJ) | `MDItemCopyAttribute(s)`, `MDItemCopyAttributesBulk`, `MDQueryCreate/Execute/Stop/EnableUpdates/DisableUpdates/GetResultCount/GetResultAtIndex/GetAttributeValueOfResultAtIndex`, `kMDItemPath`, 5 MDQuery key slots | `Win32CoreServicesProvider.cpp` |
| libSystem | libdispatch (`dispatch_async/sync/once`, groups, queues, `OS_dispatch_queue`), os_log including `__os_log_*_impl`, XPC client calls, Blocks runtime, `_Unwind_Resume` | `Win32LibSystemProvider.cpp` |
| CoreFoundation / Foundation | run-loop modes, empty collection singletons, `kCFBundleShortVersionStringKey`, `_CFBundleCreateUnique`, `NSCocoaErrorDomain`, localized-error keys, `NSFileImmutable`, `NSStringFromClass`, `NSPageSize`, `NSRound*`, `NSCopyMemoryPages`, `NSLog(v)`, 123 NSString constants | `Win32CoreFoundationRuntime.cpp`, `Win32FoundationRuntime.cpp` |
| AppKit | `NSViewController`, `NSWindowController`, `NSSavePanel`, `NSRunningApplication`, `_NSImageNameApplicationIcon`, `_NSModalPanelRunLoopMode` | `Win32AppKitRuntime.cpp`, `ApplicationRuntime.cpp` |
| Security | `AuthorizationCreate/Free/CopyRights/MakeExternalForm/RightGet/RightSet` | `Win32SecurityProvider.cpp` (fail-closed rights) |
| UTType | `UTTypeRTF` | `Win32UniformTypeIdentifiersProvider.cpp` |
| PackageKit | 5 model classes + `PKInstallErrorDomain` | `Win32PackageKitProvider.cpp` |

Raw data (git-ignored): `_runtime-fixtures/xcode-27.3-windows-imports.tsv`.
Working copies used for this report:
`C:\Users\marco\AppData\Local\Temp\opencode\xcode-audit-all-11.tsv` (73,738 rows)
and `xcode-audit-static-11.tsv` (0 rows).

## SwiftUIProbe shared-cache runtime audit (2026-12-17)

Guest: `_runtime-fixtures/swiftui-probe/SwiftUIProbe.app` with
`--darwin-runtime-root _runtime-fixtures/mac-runtime-26.2`.
The loader plans 66 guest images and links 153,499 fixups.

Audit before provider batch: **4,166** unresolved strong imports across 19
guest images:
`@rpath/MJ` 534, `@rpath/MSys` 526, CoreGraphics guest 387, `@rpath/M1` 275,
`@rpath/MI` 206, `<self>` 157, `@rpath/CFN` 141, AppKit guest 140, missing
runtime-root images/routed libraries 1,285, guest image imports 808.

After the Win32 provider batch: **3,582** rows.

| Provider | Before | After | Delta |
|---|---:|---:|---:|
| `@rpath/MSys.framework/MSys` (libSystem) | 526 | 369 | -157 |
| `@rpath/MJ.framework/MJ` (CoreServices) | 534 | 225 | -309 |
| `@rpath/CFN.framework/CFN` (CFNetwork) | 141 | 61 | -80 |
| `/usr/lib/libobjc.A.dylib` | 101 | 63 | -38 |
| Total (all providers) | 4,166 | 3,582 | -584 |

Batches added in `Win32LibSystemProvider.cpp`, `Win32DarwinMath.cpp`,
`Win32CoreServicesProvider.cpp`, `Win32CFNetworkProvider.cpp`,
`Win32LibObjCProvider.cpp`, `Win32LibSystemPrimitives.cpp` and the
`DarwinBridgeABI.cpp` catalog:

- Real sandbox extension class data (`APP_SANDBOX_READ/WRITE`, `MACH`,
  `IOKIT_CLIENT`, `IOS_SANDBOX_*`); documented as `const char *const`.
- libSystem/math/string/dyld/malloc/pthread helpers (`ceil`, `floor`,
  `scalbn`, `frexpf`, `nan`, `j0/j1/y0/y1`, `bcmp`, `index`, `stpcpy`,
  `stpncpy`, `strtol_l`/`strtoul_l`/`strtoimax_l`, zone allocation wrappers,
  `dyld_get_active_platform`, dyld image slide/path/UUID, immutable/shared
  cache probes, `qos_class_main`, `pthread_atfork`, `inet_addr`, OS activity/
  sandbox/ASL fail-closed surface).
- CoreServices: `NSMetadataItem*Key` -> documented `kMDItem*` values,
  10 additional kMDItem attributes, deprecated `kUTType*` UTI strings,
  `UTTypeEqual`/hash/OSType conversion, empty Spotlight query functions, and
  fail-closed NULL slots for unpublished private LaunchServices keys.
- CFNetwork: Objective-C class/metaclass identities for the Foundation
  networking classes and fail-closed CFHTTPMessage/CFStream surface.
- libobjc: `class_getVersion`/`setVersion`, `class_getProperty`,
  `method_getDescription`/return/argument type accessors, selector lookup,
  `object_getMethodImplementation`, `objc_copyImageNames`, weak-ref OrNil
  variants and `objc_loadWeak`.

Execution classification: **missing host-provider symbol** in CoreFoundation.
First remaining blocker:
`_SANDBOX_CHECK_ALLOW_APPROVAL` (CoreFoundation <- MSys). Its ABI is private
`const sandbox_filter_type` data with no published Apple header value in the
local SDK; it is deliberately left unbound rather than guessed. After the
sandbox check/extension flag data are supplied from a verified source, the
next barriers are the private `CoreServicesInternal` image's 67 strong imports
and the `cache_*`/`filesec_*`/`vproc_*`/dispatch-4CF private libSystem surface.
Guest-image self references (`<self>`, 157) and missing runtime-root guest
images/routed libraries (1,285) require loader/export or extra runtime-root
image work, not Win32 provider stubs.
