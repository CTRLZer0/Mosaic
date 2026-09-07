#!/usr/bin/env python3
"""Run Mosaic Compact Storage's APFS regression probe on an installed iOS device."""

import argparse
import json
import pathlib
import plistlib
import subprocess
import tempfile
import time
import uuid


def run(*args: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(args, text=True, capture_output=True, check=check)


def copy_report(device: str, bundle_id: str, destination: pathlib.Path) -> bool:
    result = run(
        "xcrun", "devicectl", "device", "copy", "from",
        "--device", device,
        "--domain-type", "appDataContainer",
        "--domain-identifier", bundle_id,
        "--source", "Documents/compact-storage-device-probe.plist",
        "--destination", str(destination),
        check=False,
    )
    return result.returncode == 0 and destination.is_file()


def validate(report: dict, run_id: str) -> list[str]:
    failures: list[str] = []
    expected = {
        "runID": run_id,
        "status": "pass",
        "directCloneRC": 0,
        "copyfileCloneRC": 0,
        "exactClonedFiles": 1,
        "deltaClonedFiles": 1,
        "cowIsolated": True,
    }
    for key, value in expected.items():
        if report.get(key) != value:
            failures.append(f"{key}={report.get(key)!r}, expected {value!r}")
    if int(report.get("deltaSharedBytes", 0)) < 900 * 1024:
        failures.append(f"deltaSharedBytes={report.get('deltaSharedBytes')!r}, expected >= 921600")
    return failures


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("device", help="CoreDevice identifier or device name")
    parser.add_argument("--bundle-id", default="dev.mosaic.Mobile")
    parser.add_argument("--app", type=pathlib.Path, help="optionally install this .app before probing")
    parser.add_argument("--timeout", type=float, default=10.0)
    args = parser.parse_args()

    if args.app is not None:
        run("xcrun", "devicectl", "device", "install", "app",
            "--device", args.device, str(args.app))

    run_id = str(uuid.uuid4())
    environment = json.dumps({
        "MOSAIC_AUTOTEST_COMPACT_STORAGE": "1",
        "MOSAIC_AUTOTEST_COMPACT_STORAGE_RUN_ID": run_id,
    })
    launched = run(
        "xcrun", "devicectl", "device", "process", "launch",
        "--device", args.device, "--terminate-existing",
        "-e", environment, args.bundle_id,
    )
    if launched.returncode != 0:
        raise SystemExit(launched.stderr or launched.stdout)

    deadline = time.monotonic() + args.timeout
    with tempfile.TemporaryDirectory(prefix="mosaic-compact-device-") as td:
        report_path = pathlib.Path(td) / "probe.plist"
        report = None
        while time.monotonic() < deadline:
            report_path.unlink(missing_ok=True)
            if copy_report(args.device, args.bundle_id, report_path):
                try:
                    with report_path.open("rb") as handle:
                        candidate = plistlib.load(handle)
                    if candidate.get("runID") == run_id:
                        report = candidate
                        break
                except (OSError, plistlib.InvalidFileException):
                    pass
            time.sleep(0.25)

    if report is None:
        raise SystemExit("Compact Storage device probe did not publish a fresh report.")
    failures = validate(report, run_id)
    if failures:
        print(plistlib.dumps(report).decode(), end="")
        raise SystemExit("Compact Storage device probe failed: " + "; ".join(failures))

    print(
        "compact storage device probe passed: "
        f"exact={report['exactClonedFiles']} "
        f"delta={report['deltaClonedFiles']} "
        f"shared={report['deltaSharedBytes']} "
        f"cow={str(report['cowIsolated']).lower()}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
