#!/usr/bin/env python3
import pathlib
import platform
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]

if platform.system() != "Darwin":
    print("compact storage runtime contract skipped: APFS clonefile requires Darwin")
    raise SystemExit(77)

with tempfile.TemporaryDirectory(prefix="mosaic-compact-test-") as td:
    binary = pathlib.Path(td) / "compact-storage-harness"
    command = [
        "xcrun", "clang++", "-fobjc-arc", "-std=c++20",
        "-framework", "Foundation",
        "-I", str(ROOT / "apps/mobile-host/include/library/storage"),
        str(ROOT / "apps/mobile-host/src/library/storage/MosaicCompactStorage.mm"),
        str(ROOT / "tests/compact_storage_harness.mm"),
        "-o", str(binary),
    ]
    subprocess.run(command, check=True)
    completed = subprocess.run([str(binary)], text=True, capture_output=True)
    if completed.returncode != 0:
        sys.stderr.write(completed.stdout)
        sys.stderr.write(completed.stderr)
        raise SystemExit(completed.returncode)
    sys.stdout.write(completed.stdout)
