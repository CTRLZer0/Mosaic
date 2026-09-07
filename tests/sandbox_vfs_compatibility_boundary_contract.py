#!/usr/bin/env python3
"""Compatibility contract for Mosaic's VFS-only sandbox boundary."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import textwrap

ROOT = Path(__file__).resolve().parents[1]
SYS = ROOT / "src/compatibility/shims/ios/system"
RUNNER = ROOT / "ios/MosaicAOT/Sources/MosaicAOTRunnerHandler.swift"
CC = shutil.which("clang") or shutil.which("cc")
if CC is None:
    raise SystemExit("C compiler unavailable")


def build(root: Path) -> Path:
    source = root / "vfs_compat.c"
    output = root / "vfs_compat"
    source.write_text(textwrap.dedent(r'''
        #include <stdio.h>
        #include <stdlib.h>
        #include "MosaicSandboxFastPath.h"
        #include "MosaicSandboxRuntimeConfig.h"

        static void emit(const char* name, int value) { printf("%s=%d\n", name, value); }
        int main(int argc, char** argv) {
            if (argc != 9) return 64;
            setenv("MOSAIC_SANDBOX_ENABLED", "1", 1);
            setenv("MOSAIC_SANDBOX_MODE", "compatible", 1);
            setenv("MOSAIC_GUEST_ROOT", argv[1], 1);
            setenv("MOSAIC_CLI_ROOT", argv[1], 1);
            setenv("MOSAIC_SANDBOX_APPDATA_ROOT", argv[2], 1);
            setenv("MOSAIC_SANDBOX_OWN_APPDATA_ROOT", argv[3], 1);
            setenv("MOSAIC_SANDBOX_DATA_ROOT", argv[4], 1);
            if (!mosaicSandboxFreezeEnvironment()) return 65;
            emit("files-compatible", mosaicSandboxFastPathWouldAllowFilesystem(argv[5], "write"));
            emit("shared-compatible", mosaicSandboxFastPathWouldAllowFilesystem(argv[6], "read"));
            emit("own-appdata", mosaicSandboxFastPathWouldAllowFilesystem(argv[7], "write"));
            emit("foreign-appdata-denied", !mosaicSandboxFastPathWouldAllowFilesystem(argv[8], "read"));
            emit("foreign-alias-denied", !mosaicSandboxFastPathWouldAllowFilesystem("ALIAS_PLACEHOLDER", "read"));
            emit("own-anchor-remove-denied", !mosaicSandboxFastPathWouldAllowFilesystem(argv[3], "remove"));
            emit("data-anchor-remove-denied", !mosaicSandboxFastPathWouldAllowFilesystem(argv[4], "remove"));
            return 0;
        }
    ''').replace("ALIAS_PLACEHOLDER", str(root / "MosaicVFS/Files/foreign-link")), encoding="utf-8")
    subprocess.run([CC, "-std=c11", "-D_DARWIN_C_SOURCE", "-D_POSIX_C_SOURCE=200809L",
                    "-I", str(SYS), str(source), str(SYS / "MosaicSandboxRuntimeConfig.c"),
                    "-o", str(output)], check=True)
    return output


def main() -> int:
    runner = RUNNER.read_text(encoding="utf-8")
    if 'let sandboxActive = sandboxMode == "compatible" || sandboxMode == "strict"' not in runner:
        raise AssertionError("Audit/Disabled must not activate per-app filesystem remapping")
    with tempfile.TemporaryDirectory(prefix="mosaic-vfs-compat-") as tmp:
        root = Path(tmp)
        vfs = root / "MosaicVFS"
        files = vfs / "Files"
        shared = vfs / "Shared"
        appdata = vfs / "AppData"
        own = appdata / "entry-a"
        foreign = appdata / "entry-b"
        data = own / "Data"
        for path in (files, shared, data, foreign): path.mkdir(parents=True, exist_ok=True)
        files_item = files / "project.txt"; files_item.write_text("x")
        shared_item = shared / "shared.txt"; shared_item.write_text("x")
        own_item = data / "state.txt"; own_item.write_text("x")
        foreign_item = foreign / "secret.txt"; foreign_item.write_text("x")
        (files / "foreign-link").symlink_to(foreign_item)
        exe = build(root)
        result = subprocess.run([str(exe), str(vfs), str(appdata), str(own), str(data),
                                 str(files_item), str(shared_item), str(own_item), str(foreign_item)],
                                check=True, text=True, capture_output=True)
        values = dict(line.split("=", 1) for line in result.stdout.splitlines())
        failed = sorted(k for k, v in values.items() if v != "1")
        if failed:
            raise AssertionError(f"VFS compatibility boundary failures {failed}: {values}")
    print("mosaic VFS compatibility boundary contract passed")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
