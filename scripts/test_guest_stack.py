#!/usr/bin/env python3
"""Build and execute the real ARM64 guest stack at debug/release optimization."""
import pathlib
import platform
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]


def main():
    if platform.system() != "Darwin" or platform.machine() != "arm64":
        print("SKIP: the ARM64 Apple guest stack contract requires an Apple Silicon Mac")
        return
    with tempfile.TemporaryDirectory(prefix="mosaic-stack-contract-") as directory:
        for optimization in ("-O0", "-O2"):
            executable = str(pathlib.Path(directory) / ("stack" + optimization))
            subprocess.run([
                "xcrun", "--sdk", "macosx", "clang", optimization,
                "-I", str(ROOT / "ios/MosaicAOT/Sources"),
                str(ROOT / "tests/guest_stack_contract.c"),
                str(ROOT / "ios/MosaicAOT/Sources/MosaicAOTGuestStack.c"),
                "-o", executable,
            ], check=True, timeout=60)
            subprocess.run([executable], check=True, timeout=15)


if __name__ == "__main__":
    main()
