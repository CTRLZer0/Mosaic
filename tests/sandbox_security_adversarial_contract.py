#!/usr/bin/env python3
"""Adversarial host contract for Mosaic's C sandbox fast path."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import textwrap

ROOT = Path(__file__).resolve().parents[1]
SYS = ROOT / "src/compatibility/shims/ios/system"
COMPILER = shutil.which("clang") or shutil.which("cc")
if COMPILER is None:
    raise SystemExit("C compiler unavailable")


def build_harness(directory: Path) -> Path:
    source = directory / "sandbox_attacker.c"
    executable = directory / "sandbox_attacker"
    source.write_text(textwrap.dedent(r'''
        #include <stdio.h>
        #include <stdlib.h>
        #include <string.h>
        #include "MosaicSandboxFastPath.h"
        #include "MosaicSandboxRuntimeConfig.h"

        static void emit(const char* name, int value) {
            printf("%s=%d\n", name, value);
        }
        int main(int argc, char** argv) {
            if (argc != 6) return 64;
            const char* bundle = argv[1];
            const char* data = argv[2];
            const char* outside = argv[3];
            const char* insideLib = argv[4];
            const char* escapeLib = argv[5];

            setenv("MOSAIC_SANDBOX_ENABLED", "1", 1);
            setenv("MOSAIC_SANDBOX_MODE", "strict", 1);
            setenv("MOSAIC_GUEST_BUNDLE_PATH", bundle, 1);
            setenv("MOSAIC_SANDBOX_DATA_ROOT", data, 1);
            setenv("MOSAIC_SANDBOX_VIOLATION_ACTION", "deny", 1);
            setenv("MOSAIC_SANDBOX_TRANSPORT_ID", "slot0-g7", 1);
            setenv("MOSAIC_RUNNER_SLOT", "0", 1);
            setenv("MOSAIC_RUNNER_GENERATION", "7", 1);
            if (!mosaicSandboxFreezeEnvironment()) return 65;

            emit("frozen", mosaicSandboxEnvironmentFrozen());
            emit("strict-mode", mosaicSandboxFastPathMode() == MOSAIC_SANDBOX_MODE_STRICT);
            emit("inside-exec", mosaicSandboxFastPathWouldAllowExec(insideLib));
            emit("outside-exec", mosaicSandboxFastPathWouldAllowExec(outside));
            char dataChild[PATH_MAX];
            snprintf(dataChild, sizeof(dataChild), "%s/child", data);
            emit("data-child-create", mosaicSandboxFastPathWouldAllowFilesystem(dataChild, "create"));
            emit("data-anchor-write-denied", !mosaicSandboxFastPathWouldAllowFilesystem(data, "write"));
            setenv("MOSAIC_SANDBOX_ENABLED", "0", 1);
            setenv("MOSAIC_SANDBOX_MODE", "disabled", 1);
            setenv("MOSAIC_GUEST_BUNDLE_PATH", outside, 1);
            setenv("MOSAIC_SANDBOX_USER_WRITE_ROOTS", outside, 1);
            setenv("MOSAIC_SANDBOX_EXTRA_EXEC_ROOTS", outside, 1);
            setenv("MOSAIC_SANDBOX_VIOLATION_ACTION", "allow-audit", 1);
            setenv("MOSAIC_RUNNER_GENERATION", "999", 1);

            emit("tamper-mode-still-strict",
                 mosaicSandboxFastPathMode() == MOSAIC_SANDBOX_MODE_STRICT);
            emit("tamper-outside-exec-denied",
                 !mosaicSandboxFastPathWouldAllowExec(outside));
            emit("tamper-outside-write-denied",
                 !mosaicSandboxFastPathWouldAllowFilesystem(outside, "write"));
            emit("tamper-action-frozen",
                 strcmp(mosaicSandboxConfigValue("MOSAIC_SANDBOX_VIOLATION_ACTION"), "deny") == 0);
            emit("tamper-generation-frozen",
                 strcmp(mosaicSandboxConfigValue("MOSAIC_RUNNER_GENERATION"), "7") == 0);

            emit("private-var-alias",
                 mosaicSandboxFastPathWithin("/private/var/mobile/x", "/var/mobile"));
            emit("private-arbitrary-not-alias",
                 !mosaicSandboxFastPathWithin("/private/foo/x", "/foo"));
            emit("prefix-collision-denied",
                 !mosaicSandboxFastPathWithin("/trusted2/file", "/trusted"));
            emit("symlink-escape-denied",
                 !mosaicSandboxFastPathWouldAllowDynamicLoad(escapeLib));
            emit("inside-load-allowed",
                 mosaicSandboxFastPathWouldAllowDynamicLoad(insideLib));
            return 0;
        }
    '''), encoding="utf-8")
    subprocess.run([
        COMPILER, "-std=c11", "-D_DARWIN_C_SOURCE", "-D_POSIX_C_SOURCE=200809L",
        "-I", str(SYS), str(source), str(SYS / "MosaicSandboxRuntimeConfig.c"),
        "-o", str(executable),
    ], check=True)
    return executable


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="mosaic-sandbox-security-") as tmp:
        root = Path(tmp)
        bundle = root / "Guest.app"
        frameworks = bundle / "Contents/Frameworks"
        data = root / "Data"
        outside = root / "Outside"
        frameworks.mkdir(parents=True)
        data.mkdir()
        outside.mkdir()
        inside_lib = frameworks / "Inside.dylib"
        outside_lib = outside / "Outside.dylib"
        inside_lib.write_bytes(b"inside")
        outside_lib.write_bytes(b"outside")
        escape = frameworks / "escape"
        escape.symlink_to(outside, target_is_directory=True)
        escape_lib = escape / "Outside.dylib"

        harness = build_harness(root)
        result = subprocess.run([
            str(harness), str(bundle), str(data), str(outside_lib),
            str(inside_lib), str(escape_lib),
        ], check=True, text=True, capture_output=True)
        values = dict(line.split("=", 1) for line in result.stdout.splitlines())
        required_true = {
            "frozen", "strict-mode", "inside-exec", "data-child-create",
            "data-anchor-write-denied",
            "tamper-mode-still-strict", "tamper-outside-exec-denied",
            "tamper-outside-write-denied", "tamper-action-frozen",
            "tamper-generation-frozen", "private-var-alias",
            "private-arbitrary-not-alias", "prefix-collision-denied",
            "symlink-escape-denied", "inside-load-allowed",
        }
        if values.get("outside-exec") != "0":
            raise AssertionError(f"outside exec unexpectedly allowed: {values}")
        failed = sorted(name for name in required_true if values.get(name) != "1")
        if failed:
            raise AssertionError(f"sandbox adversarial failures {failed}: {values}")
        print("mosaic sandbox adversarial security contract passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
