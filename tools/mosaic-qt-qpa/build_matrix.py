#!/usr/bin/env python3
"""Build exact-minor Mosaic Qt QPA facades from local Qt SDKs.

The tool never downloads Qt. Explicit --qt-prefix FAMILY=PATH entries have
priority. --discover scans conventional Qt Online Installer/Homebrew locations
and selects the newest installed patch for each supported minor family.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

SUPPORTED = ("6.5", "6.6", "6.7", "6.8", "6.9", "6.10", "6.11")
_VERSION_PATTERN = re.compile(r"PACKAGE_VERSION\s+\"([0-9]+(?:\.[0-9]+){1,2})\"")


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


def version_tuple(version: str) -> tuple[int, int, int]:
    parts = [int(part) for part in version.split(".")]
    while len(parts) < 3:
        parts.append(0)
    return tuple(parts[:3])


def qt_version_for_prefix(prefix: Path) -> str | None:
    version_file = prefix / "lib/cmake/Qt6/Qt6ConfigVersion.cmake"
    try:
        text = version_file.read_text(encoding="utf-8", errors="replace")
    except OSError:
        text = ""
    match = _VERSION_PATTERN.search(text)
    if match:
        return match.group(1)

    for executable in (prefix / "bin/qmake", prefix / "bin/qmake6", prefix / "bin/qtpaths6"):
        if not executable.is_file():
            continue
        command = [str(executable), "-query", "QT_VERSION"] if "qmake" in executable.name else [str(executable), "--qt-version"]
        try:
            value = subprocess.check_output(command, text=True, stderr=subprocess.DEVNULL).strip()
        except (OSError, subprocess.CalledProcessError):
            continue
        if re.fullmatch(r"[0-9]+(?:\.[0-9]+){1,2}", value):
            return value
    return None


def discovered_qt_prefixes() -> dict[str, Path]:
    configs: set[Path] = set()
    home = Path.home()
    patterns = [
        home / "Qt/*/macos/lib/cmake/Qt6/Qt6Config.cmake",
        home / "Qt/*/clang_64/lib/cmake/Qt6/Qt6Config.cmake",
        Path("/opt/homebrew/Cellar/qt/*/lib/cmake/Qt6/Qt6Config.cmake"),
        Path("/usr/local/Cellar/qt/*/lib/cmake/Qt6/Qt6Config.cmake"),
    ]
    for cellar in (Path("/opt/homebrew/Cellar"), Path("/usr/local/Cellar")):
        if cellar.is_dir():
            for formula in cellar.glob("qt@*"):
                patterns.append(formula / "*/lib/cmake/Qt6/Qt6Config.cmake")

    roots = [Path(value).expanduser() for value in os.environ.get("MOSAIC_QT_SDK_ROOTS", "").split(os.pathsep) if value]
    for root in roots:
        patterns.append(root / "*/lib/cmake/Qt6/Qt6Config.cmake")
        patterns.append(root / "*/macos/lib/cmake/Qt6/Qt6Config.cmake")
        patterns.append(root / "*/clang_64/lib/cmake/Qt6/Qt6Config.cmake")

    import glob
    for pattern in patterns:
        for raw in glob.glob(str(pattern)):
            configs.add(Path(raw).resolve())

    selected: dict[str, tuple[tuple[int, int, int], Path]] = {}
    for config in sorted(configs):
        suffix = Path("lib/cmake/Qt6/Qt6Config.cmake")
        try:
            prefix = config.parents[len(suffix.parts) - 1]
        except IndexError:
            continue
        version = qt_version_for_prefix(prefix)
        if version is None:
            continue
        parts = version_tuple(version)
        family = f"{parts[0]}.{parts[1]}"
        if family not in SUPPORTED:
            continue
        current = selected.get(family)
        if current is None or parts > current[0]:
            selected[family] = (parts, prefix)

    return {family: value[1] for family, value in selected.items()}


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
    parser.add_argument(
        "--discover",
        action="store_true",
        help="discover local Qt Online Installer/Homebrew SDKs without downloading anything",
    )
    parser.add_argument("--build-root", type=Path, default=Path("build/qt-qpa"))
    parser.add_argument("--output", type=Path, default=Path("build/qt-qpa-package"))
    parser.add_argument("--generator", default="Ninja")
    parser.add_argument("--configuration", default="Release")
    parser.add_argument("--clean", action="store_true")
    args = parser.parse_args()

    prefixes: dict[str, Path] = {}
    if args.discover:
        prefixes.update(discovered_qt_prefixes())
        for family, prefix in sorted(prefixes.items()):
            print(f"[MosaicQtQPA] discovered Qt {family}: {prefix}")

    for family, prefix in args.qt_prefix:
        prefixes[family] = prefix

    if not prefixes:
        parser.error(
            "no Qt SDKs available; pass --qt-prefix FAMILY=PATH or install a supported Qt SDK and use --discover"
        )

    source = Path(__file__).resolve().parent
    repository = source.parents[1]
    build_root = (repository / args.build_root).resolve() if not args.build_root.is_absolute() else args.build_root
    output = (repository / args.output).resolve() if not args.output.is_absolute() else args.output

    if args.clean:
        shutil.rmtree(build_root, ignore_errors=True)
        shutil.rmtree(output, ignore_errors=True)
    build_root.mkdir(parents=True, exist_ok=True)
    output.mkdir(parents=True, exist_ok=True)

    # The manifest is authoritative. Remove a family left by an older local
    # SDK so runtime discovery cannot select an unreported/stale facade.
    shutil.rmtree(output / "MosaicQtQPA", ignore_errors=True)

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
            # The facade is a host-side macOS module even when Xcode invokes
            # this custom target as a dependency of the iOS application.
            # Do not inherit SDKROOT=iphoneos from the parent xcodebuild.
            "-DCMAKE_OSX_SYSROOT=macosx",
            "-DCMAKE_OSX_ARCHITECTURES=arm64",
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
