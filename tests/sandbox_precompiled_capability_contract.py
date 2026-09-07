#!/usr/bin/env python3
"""Adversarial contract for frozen operation-specific sandbox capabilities."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import textwrap

ROOT = Path(__file__).resolve().parents[1]
SYS = ROOT / "src/compatibility/shims/ios/system"
CC = shutil.which("clang") or shutil.which("cc")
if CC is None:
    raise SystemExit("C compiler unavailable")


def record(operation: str, scope: str, path: Path) -> str:
    st = path.lstat()
    return f"{operation},{scope},{st.st_dev},{st.st_ino},{str(path).encode().hex()}"


def build(root: Path) -> Path:
    source = root / "capability_attacker.c"
    source.write_text(textwrap.dedent(r"""
        #include <stdio.h>
        #include <stdlib.h>
        #include <string.h>
        #include <sys/stat.h>
        #include <unistd.h>
        #include "MosaicSandboxFastPath.h"
        #include "MosaicSandboxRuntimeConfig.h"

        static void emit(const char* name, int value) { printf("%s=%d\n", name, value); }

        int main(int argc, char** argv) {
            if (argc != 11) return 64;
            const char* data = argv[1];
            const char* cache = argv[2];
            const char* temp = argv[3];
            const char* sibling = argv[4];
            const char* exact = argv[5];
            const char* exactSibling = argv[6];
            const char* subtree = argv[7];
            const char* subtreeChild = argv[8];
            const char* outside = argv[9];
            const char* capabilities = argv[10];

            setenv("MOSAIC_SANDBOX_ENABLED", "1", 1);
            setenv("MOSAIC_SANDBOX_MODE", "strict", 1);
            setenv("MOSAIC_SANDBOX_DATA_ROOT", data, 1);
            setenv("MOSAIC_SANDBOX_CACHE_ROOT", cache, 1);
            setenv("MOSAIC_SANDBOX_TEMP_ROOT", temp, 1);
            setenv("MOSAIC_SANDBOX_CAPABILITIES_V1", capabilities, 1);
            if (!mosaicSandboxFreezeEnvironment()) return 65;

            char dataChild[4096], cacheChild[4096], tempChild[4096], siblingChild[4096];
            snprintf(dataChild, sizeof(dataChild), "%s/file", data);
            snprintf(cacheChild, sizeof(cacheChild), "%s/file", cache);
            snprintf(tempChild, sizeof(tempChild), "%s/file", temp);
            snprintf(siblingChild, sizeof(siblingChild), "%s/file", sibling);
            emit("private-data-child-write", mosaicSandboxFastPathWouldAllowFilesystem(dataChild, "create"));
            emit("private-cache-child-write", mosaicSandboxFastPathWouldAllowFilesystem(cacheChild, "create"));
            emit("private-temp-child-write", mosaicSandboxFastPathWouldAllowFilesystem(tempChild, "create"));
            emit("private-data-anchor-write-denied", !mosaicSandboxFastPathWouldAllowFilesystem(data, "write"));
            emit("private-data-anchor-remove-denied", !mosaicSandboxFastPathWouldAllowFilesystem(data, "remove"));
            emit("cross-app-sibling-denied", !mosaicSandboxFastPathWouldAllowFilesystem(siblingChild, "read"));

            emit("exact-read", mosaicSandboxFastPathWouldAllowFilesystem(exact, "read"));
            emit("exact-no-prefix-widen", !mosaicSandboxFastPathWouldAllowFilesystem(exactSibling, "read"));
            emit("exact-operation-bound", !mosaicSandboxFastPathWouldAllowFilesystem(exact, "write"));
            emit("subtree-read", mosaicSandboxFastPathWouldAllowFilesystem(subtreeChild, "read"));
            emit("subtree-operation-bound", !mosaicSandboxFastPathWouldAllowFilesystem(subtreeChild, "write"));

            setenv("MOSAIC_SANDBOX_CAPABILITIES_V1", "read,t,0,0,2f", 1);
            setenv("MOSAIC_SANDBOX_DATA_ROOT", outside, 1);
            emit("environment-capability-tamper-denied",
                 !mosaicSandboxFastPathWouldAllowFilesystem(outside, "read"));

            char oldRoot[4096];
            snprintf(oldRoot, sizeof(oldRoot), "%s.old", subtree);
            rename(subtree, oldRoot);
            mkdir(subtree, 0700);
            char replacement[4096];
            snprintf(replacement, sizeof(replacement), "%s/child", subtree);
            FILE* f = fopen(replacement, "w"); if (f != NULL) { fputs("replacement", f); fclose(f); }
            emit("retargeted-subtree-anchor-denied",
                 !mosaicSandboxFastPathWouldAllowFilesystem(replacement, "read"));
            return 0;
        }
    """), encoding="utf-8")
    exe = root / "capability_attacker"
    subprocess.run([
        CC, "-std=c11", "-D_DARWIN_C_SOURCE", "-D_POSIX_C_SOURCE=200809L",
        "-I", str(SYS), str(source), str(SYS / "MosaicSandboxRuntimeConfig.c"),
        "-o", str(exe),
    ], check=True)
    return exe


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="mosaic-precompiled-cap-") as tmp:
        root = Path(tmp)
        app_a = root / "AppData" / "entry-a"
        app_b = root / "AppData" / "entry-b"
        data, cache, temp = app_a / "Data", app_a / "Cache", app_a / "Temp"
        sibling = app_b / "Data"
        for path in [data, cache, temp, sibling]:
            path.mkdir(parents=True)
        exact_dir = root / "Files"
        exact_dir.mkdir()
        exact = exact_dir / "allowed.txt"
        exact.write_text("allowed")
        exact_sibling = exact_dir / "allowed.txt.child"
        exact_sibling.write_text("no")
        subtree = root / "Shared" / "Workspace"
        subtree.mkdir(parents=True)
        subtree_child = subtree / "child"
        subtree_child.write_text("child")
        outside = root / "Outside"
        outside.mkdir()
        caps = ";".join([
            record("read", "e", exact),
            record("read", "t", subtree),
        ])
        result = subprocess.run([
            str(build(root)), str(data), str(cache), str(temp), str(sibling),
            str(exact), str(exact_sibling), str(subtree), str(subtree_child),
            str(outside), caps,
        ], check=True, text=True, capture_output=True)
        values = dict(line.split("=", 1) for line in result.stdout.splitlines())
        expected = {
            "private-data-child-write", "private-cache-child-write", "private-temp-child-write",
            "private-data-anchor-write-denied", "private-data-anchor-remove-denied",
            "cross-app-sibling-denied", "exact-read", "exact-no-prefix-widen",
            "exact-operation-bound", "subtree-read", "subtree-operation-bound",
            "environment-capability-tamper-denied", "retargeted-subtree-anchor-denied",
        }
        failed = sorted(name for name in expected if values.get(name) != "1")
        if failed:
            raise AssertionError(f"capability contract failed {failed}: {values}")
    print("mosaic precompiled sandbox capability contract passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
