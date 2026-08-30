#!/usr/bin/env python3
"""Build exact-minor Mosaic Qt QPA facades from preinstalled Qt SDKs.

This tool never downloads Qt. Each --qt-prefix entry is FAMILY=PATH, for
example --qt-prefix 6.5=/opt/Qt/6.5.3/macos. CMake verifies that the selected
SDK actually belongs to the requested private-ABI family.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

SUPPORTED = ("6.5", "6.6", "6.7", "6.8", "6.9", "6.10", "6.11")


def parse_prefix(value: str) -> tuple[str, Path]:
    family, separator, raw_path = value.partition("=")
    if not separator or family not in SUPPORTED or not raw_path:
        raise argparse.ArgumentTypeError(
            f"expected FAMILY=PATH with FAMILY in {', '.join(SUPPORTED)}"
        )
    path = Path(raw_path).expanduser().resolve()
    if not path.exists():
        raise argparse.ArgumentTypeError(f"Qt prefix does not exist: {path}")
    return family, path


def run(command: list[str], cwd: Path | None = None) -> None:
    printable = " ".join(command)
    print(f"[MosaicQtQPA] {printable}")
    subprocess.run(command, cwd=cwd, check=True)


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--qt-prefix",
        action="append",
        default=[],
        type=parse_prefix,
        metavar="FAMILY=PATH",
        help="exact Qt SDK prefix; repeat for each family",
    )
    parser.add_argument("--build-root", type=Path, default=Path("build/qt-qpa"))
    parser.add_argument("--output", type=Path, default=Path("build/qt-qpa-package"))
    parser.add_argument("--generator", default="Ninja")
    parser.add_argument("--configuration", default="Release")
    parser.add_argument("--clean", action="store_true")
    args = parser.parse_args()

    if not args.qt_prefix:
        parser.error("at least one --qt-prefix FAMILY=PATH is required")

    prefixes: dict[str, Path] = {}
    for family, prefix in args.qt_prefix:
        if family in prefixes:
            parser.error(f"duplicate Qt family: {family}")
        prefixes[family] = prefix

    source = Path(__file__).resolve().parent
    repository = source.parents[1]
    build_root = (repository / args.build_root).resolve() if not args.build_root.is_absolute() else args.build_root
    output = (repository / args.output).resolve() if not args.output.is_absolute() else args.output

    if args.clean:
        shutil.rmtree(build_root, ignore_errors=True)
        shutil.rmtree(output, ignore_errors=True)
    build_root.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)

    artifacts: list[dict[str, object]] = []
    for family in SUPPORTED:
        prefix = prefixes.get(family)
        if prefix is None:
            continue
        build = build_root / family
        build.mkdir(parents=True, exist_ok=True)
        run([
            "cmake", "-S", str(source), "-B", str(build),
            "-G", args.generator,
            f"-DCMAKE_PREFIX_PATH={prefix}",
            f"-DCMAKE_BUILD_TYPE={args.configuration}",
            f"-DMOSAIC_QT_QPA_EXPECTED_FAMILY={family}",
        ])
        run(["cmake", "--build", str(build), "--config", args.configuration, "--target", "qmosaic"])

        built = build / "MosaicQtQPA" / family / "platforms" / "libqmosaic.dylib"
        if not built.is_file():
            raise RuntimeError(f"CMake completed but facade is missing: {built}")
        destination = output / "MosaicQtQPA" / family / "platforms" / "libqmosaic.dylib"
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(built, destination)
        artifacts.append({
            "family": family,
            "qt_prefix": str(prefix),
            "path": str(destination.relative_to(output)),
            "sha256": sha256(destination),
            "size": destination.stat().st_size,
        })

    manifest = {
        "schema": 1,
        "policy": "exact-minor-private-abi",
        "supported_families": list(SUPPORTED),
        "built_families": [artifact["family"] for artifact in artifacts],
        "artifacts": artifacts,
    }
    manifest_path = output / "MosaicQtQPA" / "manifest.json"
    manifest_path.parent.mkdir(parents=True, exist_ok=True)
    manifest_path.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    print(f"[MosaicQtQPA] manifest: {manifest_path}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except subprocess.CalledProcessError as error:
        print(f"[MosaicQtQPA] command failed with exit code {error.returncode}", file=sys.stderr)
        raise SystemExit(error.returncode)
