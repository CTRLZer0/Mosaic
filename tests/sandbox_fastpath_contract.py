#!/usr/bin/env python3
"""Host contract for Mosaic's C sandbox compatibility fast path."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import textwrap

ROOT = Path(__file__).resolve().parents[1]
HEADER_DIR = ROOT / "src/compatibility/shims/ios/system"


def main() -> int:
    compiler = shutil.which("cc") or shutil.which("clang")
    if compiler is None:
        raise RuntimeError("C compiler unavailable")

    with tempfile.TemporaryDirectory(prefix="mosaic-sandbox-fastpath-") as directory:
        root = Path(directory)
        bundle = root / "Guest.app"
        frameworks = bundle / "Contents/Frameworks"
        extra = root / "Extra"
        outside = root / "Outside"
        frameworks.mkdir(parents=True)
        extra.mkdir()
        outside.mkdir()
        (frameworks / "libGuest.dylib").write_bytes(b"guest")
        (extra / "libExtra.dylib").write_bytes(b"extra")
        (outside / "libOutside.dylib").write_bytes(b"outside")

        source = root / "sandbox_fastpath.c"
        source.write_text(textwrap.dedent(r'''
            #include <limits.h>
            #include <stdio.h>
            #include <stdlib.h>
            #include "MosaicSandboxFastPath.h"

            int main(int argc, char** argv) {
                if (argc != 4) return 64;
                char resolved[PATH_MAX];
                setenv("MOSAIC_GUEST_BUNDLE_PATH", argv[1], 1);
                setenv("MOSAIC_SANDBOX_ENABLED", "1", 1);
                setenv("MOSAIC_SANDBOX_MODE", "strict", 1);
                printf("relative=%d\n",
                    mosaicSandboxResolveKnownRelativeLoad(
                        "libGuest.dylib", resolved, sizeof(resolved)));
                printf("strict-extra=%d\n",
                    mosaicSandboxFastPathWouldAllowDynamicLoad(argv[2]));
                setenv("MOSAIC_SANDBOX_MODE", "compatible", 1);
                setenv("MOSAIC_SANDBOX_EXTRA_EXEC_ROOTS", argv[3], 1);
                printf("compatible-extra=%d\n",
                    mosaicSandboxFastPathWouldAllowDynamicLoad(argv[2]));                setenv("MOSAIC_SANDBOX_MODE", "audit", 1);
                printf("audit=%d/%d\n",
                    mosaicSandboxFastPathWouldAllowDynamicLoad("/definitely/outside.dylib"),
                    mosaicSandboxFastPathAllowsDynamicLoad("/definitely/outside.dylib"));
                setenv("MOSAIC_SANDBOX_MODE", "strict", 1);
                setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
                printf("disabled=%d/%d\n", mosaicSandboxFastPathMode(),
                    mosaicSandboxFastPathAllowsDynamicLoad("/definitely/outside.dylib"));
                return 0;
            }
        '''), encoding="utf-8")

        executable = root / "sandbox_fastpath"
        subprocess.run([
            compiler, "-std=c11", "-D_DARWIN_C_SOURCE", "-D_POSIX_C_SOURCE=200809L",
            "-I", str(HEADER_DIR), str(source),
            str(HEADER_DIR / "MosaicSandboxRuntimeConfig.c"), "-o", str(executable),
        ], check=True)
        result = subprocess.run([
            str(executable), str(bundle), str(extra / "libExtra.dylib"), str(extra)
        ], check=True, capture_output=True, text=True)
        expected = ["relative=1", "strict-extra=0", "compatible-extra=1",
                    "audit=0/1", "disabled=0/1"]
        actual = result.stdout.strip().splitlines()
        if actual != expected:
            raise AssertionError(f"sandbox fast-path mismatch: {actual!r}")
    print("mosaic sandbox fast-path contract passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
