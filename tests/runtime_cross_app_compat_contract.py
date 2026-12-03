#!/usr/bin/env python3
"""Offline contracts for shared macOS-guest compatibility fixes.

These checks intentionally target reusable runtime contracts instead of bundle
identifiers. They cover the failure classes reproduced by PkgToolBox, Electron,
Cinemax, MemDBG and ChatGPT/Codex logs.
"""

from __future__ import annotations

from pathlib import Path
import shutil
import subprocess
import tempfile
import textwrap
import unittest


ROOT = Path(__file__).resolve().parents[1]


def source(path: str) -> str:
    return (ROOT / path).read_text(encoding="utf-8")


class CrossAppCompatibilityContracts(unittest.TestCase):
    def test_appkit_exports_conservative_version_number(self) -> None:
        data = source("src/compatibility/shims/ios/appkit/MosaicAppKitData.m")
        self.assertIn("double NSAppKitVersionNumber = 2022.0;", data)
        self.assertIn('visibility("default")', data)

    def test_appkit_exports_xcode_application_entry_point(self) -> None:
        appkit = source("src/compatibility/shims/ios/appkit/MosaicAppKitCompat.m")
        self.assertIn("int NSApplicationMain(int argc, const char* argv[])", appkit)
        self.assertIn('getenv("MOSAIC_GUEST_BUNDLE_PATH")', appkit)
        self.assertIn('info[@"NSPrincipalClass"]', appkit)
        self.assertIn('@"IDEApplicationController"', appkit)
        self.assertIn("[application run]", appkit)

    def test_runner_prefers_image_owned_main_then_reuses_lc_main(self) -> None:
        runner = source("ios/MosaicAOT/Sources/MosaicAOTRunnerHandler.swift")
        self.assertIn("mosaicGuestOwnedMain(handle, imageHeader)", runner)
        self.assertIn("mosaicLCMainEntryPoint(", runner)
        self.assertIn("else if let resolved = lcMainMetadata", runner)
        self.assertIn("entry source=LC_MAIN", runner)
        self.assertIn("entry source=image-owned-main", runner)
        main_probe = runner.index("mosaicGuestOwnedMain(handle, imageHeader)")
        lc_main_fallback = runner.index("else if let resolved = lcMainMetadata", main_probe)
        self.assertLess(main_probe, lc_main_fallback)

    def test_optional_runner_symbol_probe_cannot_leak_dlerror(self) -> None:
        runner = source("ios/MosaicAOT/Sources/MosaicAOTRunnerHandler.swift")
        probe = runner.index('dlsym(handle, "glfwGetError")')
        apple_argv = runner.index("var appleArguments", probe)
        self.assertIn("_ = dlerror()", runner[probe:apple_argv])

        facade = source("src/compatibility/shims/ios/system/MosaicDlopenCompat.c")
        self.assertIn("static _Thread_local char MosaicSyntheticDlerror", facade)
        self.assertIn("char* dlerror(void)", facade)
        self.assertIn("MosaicSetPolicyLoaderError(policyLoadPath)", facade)
        self.assertIn("MosaicSetLoaderErrorText(reason)", facade)

    def test_guest_platform_rewrite_covers_every_load_command(self) -> None:
        macho = source("apps/mobile-host/src/packaging/macho/MosaicMachO.mm")
        self.assertIn("RewriteGuestPlatforms", macho)
        body = macho[macho.index("static BOOL RewriteGuestPlatforms"):macho.index("static NSString* CompatibilityReplacement")]
        self.assertIn("header->ncmds", body)
        self.assertIn("command->cmd == kLCBuildVersion", body)
        self.assertIn("->platform = kPlatformIOS", body)
        self.assertIn("LC_VERSION_MIN_MACOSX", body)

    def test_dlopen_repairs_guest_rpath_from_bundle_closure(self) -> None:
        facade = source("src/compatibility/shims/ios/system/MosaicDlopenCompat.c")
        self.assertIn("MosaicExtractMissingRPath", facade)
        self.assertIn("MosaicTryGuestRPathFaultIn", facade)
        self.assertIn('"Contents/SharedFrameworks"', facade)
        self.assertIn('"Contents/Frameworks"', facade)
        self.assertIn('mosaicSandboxConfigValue("MOSAIC_RUNNER_FRAMEWORKS_PATH")', facade)
        self.assertIn("mosaicSandboxFastPathAllowsDynamicLoad(candidate)", facade)
        self.assertIn("RTLD_NOW | RTLD_GLOBAL", facade)
        self.assertNotIn("libXCTestSwiftSupport", facade)

    def test_converted_executable_preserves_embedded_framework_anchor(self) -> None:
        macho = source("apps/mobile-host/src/packaging/macho/MosaicMachO.mm")
        self.assertIn("RewriteConvertedExecutableAnchors", macho)
        self.assertIn("command->cmd == LC_RPATH", macho)
        self.assertIn('@"@executable_path/"', macho)
        self.assertIn('@"@loader_path/"', macho)
        self.assertIn("!RewriteConvertedExecutableAnchors(header, error)", macho)

        preparation = source("apps/mobile-host/src/runtime/launch/MosaicGuestPreparation.mm")
        self.assertIn('kDylibCacheVersion = @"22"', preparation)
        self.assertIn('kGuestBundleCacheVersion = @"50"', preparation)

    def test_patch_semantic_cache_versions_never_promote_old_patched_closures(self) -> None:
        preparation = source("apps/mobile-host/src/runtime/launch/MosaicGuestPreparation.mm")
        self.assertNotIn("ReusableGuestBundleCacheRoot", preparation)
        self.assertIn("Never use an already-patched closure as the source for a new version", preparation)
        self.assertIn("copyItemAtURL:[NSURL fileURLWithPath:bundlePath] toURL:temporaryBundle", preparation)
        self.assertIn('kGuestBundleCacheVersion = @"50"', preparation)

    def test_nsevent_local_monitors_cover_fallback_and_fast_input(self) -> None:
        appkit = source("src/compatibility/shims/ios/appkit/MosaicAppKitInput.m")
        self.assertIn("addLocalMonitorForEventsMatchingMask:(NSUInteger)mask", appkit)
        self.assertIn("+ (void)removeMonitor:(id)eventMonitor", appkit)
        apply_index = appkit.index("event = MosaicApplyLocalEventMonitors(event);")
        dispatch_index = appkit.index("((EventMessage)objc_msgSend)(MosaicEventView, selector, event);")
        self.assertLess(apply_index, dispatch_index)
        self.assertIn("if (event == nil) return nil;", appkit)

        fast_input = source("src/compatibility/shims/ios/appkit/MosaicAppKitFastInput.inc")
        fast_apply = fast_input.index("event = MosaicApplyLocalEventMonitors(event);")
        fast_dispatch = fast_input.index("((EventMessage)objc_msgSend)(eventView, selector, event);")
        self.assertLess(fast_apply, fast_dispatch)
        self.assertIn("selector = MosaicSelectorForEvent(event)", fast_input)

    def test_absolute_guest_traversal_is_canonicalized_but_escape_is_denied(self) -> None:
        compiler = shutil.which("cc") or shutil.which("clang")
        if compiler is None:
            self.skipTest("C compiler unavailable")

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            bundle = root / "Guest.app"
            macos = bundle / "Contents" / "MacOS"
            frameworks = bundle / "Contents" / "Frameworks"
            outside = root / "Outside"
            macos.mkdir(parents=True)
            frameworks.mkdir(parents=True)
            outside.mkdir()
            (frameworks / "Inside.dylib").write_bytes(b"inside")
            (outside / "Outside.dylib").write_bytes(b"outside")
            (frameworks / "escape").symlink_to(outside, target_is_directory=True)

            harness = root / "sandbox_contract.c"
            harness.write_text(
                textwrap.dedent(
                    r'''
                    #include <stdio.h>
                    #include <stdlib.h>
                    #include "MosaicSandboxFastPath.h"

                    int main(int argc, char** argv) {
                        if (argc != 4) return 64;
                        if (setenv("MOSAIC_GUEST_BUNDLE_PATH", argv[1], 1) != 0) return 65;
                        printf("%d %d\n",
                            mosaicSandboxFastPathAllowsDynamicLoad(argv[2]),
                            mosaicSandboxFastPathAllowsDynamicLoad(argv[3]));
                        return 0;
                    }
                    '''
                ),
                encoding="utf-8",
            )
            executable = root / "sandbox_contract"
            subprocess.run(
                [
                    compiler,
                    "-std=c11",
                    "-D_XOPEN_SOURCE=700",
                    "-D_DARWIN_C_SOURCE",
                    "-I",
                    str(ROOT / "src/compatibility/shims/ios/system"),
                    str(harness),
                    str(ROOT / "src/compatibility/shims/ios/system/MosaicSandboxRuntimeConfig.c"),
                    "-pthread",
                    "-o",
                    str(executable),
                ],
                check=True,
                capture_output=True,
                text=True,
            )

            valid = macos / ".." / "Frameworks" / "Inside.dylib"
            escaped = macos / ".." / "Frameworks" / "escape" / "Outside.dylib"
            result = subprocess.run(
                [str(executable), str(bundle), str(valid), str(escaped)],
                check=True,
                capture_output=True,
                text=True,
            )
            self.assertEqual(result.stdout.strip(), "1 0")


if __name__ == "__main__":
    unittest.main()
