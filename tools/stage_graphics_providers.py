#!/usr/bin/env python3
#
# Mosaic — graphics provider stager
# Copyright (C) 2026 Mosaic contributors.
# SPDX-License-Identifier: AGPL-3.0-only
#
# Copies prebuilt permissive graphics providers into one or more AOT runner
# bundles. XCFramework inputs are resolved to the iOS-device arm64 slice and
# all copied providers are validated before the existing Mosaic signing phase.
#
# Changelog:
# - 2026-08-30: validate provider-specific public exports before and after staging.

from __future__ import annotations

import argparse
import os
import pathlib
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from typing import NoReturn


_PROVIDER_NAMES = {
    "angle": "ANGLE",
    "moltenvk": "MoltenVK",
    "dawn": "Dawn",
}
_REQUIRED_PROVIDER_SYMBOLS = {
    "angle": {"eglInitialize", "eglCreateContext", "eglGetProcAddress"},
    "moltenvk": {"vkGetInstanceProcAddr"},
    "dawn": {"wgpuCreateInstance"},
}
_SAFE_EXECUTABLE = re.compile(r"^[A-Za-z0-9._+-]{1,128}$")
_MAX_FRAMEWORK_BYTES = 512 * 1024 * 1024


@dataclass(frozen=True)
class FrameworkArtifact:
    provider: str
    source: pathlib.Path
    framework: pathlib.Path
    executable: pathlib.Path


def fail(message: str) -> NoReturn:
    raise RuntimeError(message)


def read_plist(path: pathlib.Path) -> dict:
    try:
        with path.open("rb") as stream:
            value = plistlib.load(stream)
    except (OSError, plistlib.InvalidFileException) as error:
        fail(f"invalid plist {path}: {error}")
    if not isinstance(value, dict):
        fail(f"plist root is not a dictionary: {path}")
    return value


def directory_size(path: pathlib.Path) -> int:
    total = 0
    for root, directories, files in os.walk(path, followlinks=False):
        directories[:] = [name for name in directories if not (pathlib.Path(root) / name).is_symlink()]
        for name in files:
            candidate = pathlib.Path(root) / name
            if candidate.is_symlink():
                continue
            total += candidate.stat().st_size
            if total > _MAX_FRAMEWORK_BYTES:
                fail(f"framework exceeds {_MAX_FRAMEWORK_BYTES} bytes: {path}")
    return total


def select_xcframework_slice(xcframework: pathlib.Path) -> pathlib.Path:
    info = read_plist(xcframework / "Info.plist")
    libraries = info.get("AvailableLibraries")
    if not isinstance(libraries, list):
        fail(f"XCFramework has no AvailableLibraries: {xcframework}")

    matches: list[pathlib.Path] = []
    for raw in libraries:
        if not isinstance(raw, dict):
            continue
        if raw.get("SupportedPlatform") != "ios":
            continue
        if raw.get("SupportedPlatformVariant") not in (None, ""):
            # Reject simulator, Mac Catalyst and any future platform variants.
            continue
        architectures = raw.get("SupportedArchitectures")
        if not isinstance(architectures, list) or "arm64" not in architectures:
            continue
        identifier = raw.get("LibraryIdentifier")
        library_path = raw.get("LibraryPath")
        if not isinstance(identifier, str) or not isinstance(library_path, str):
            continue
        relative = pathlib.PurePosixPath(identifier) / pathlib.PurePosixPath(library_path)
        if relative.is_absolute() or ".." in relative.parts:
            fail(f"XCFramework contains an unsafe library path: {relative}")
        candidate = xcframework / pathlib.Path(relative)
        if candidate.suffix == ".framework" and candidate.is_dir():
            matches.append(candidate)

    if len(matches) != 1:
        fail(
            f"expected exactly one iOS-device arm64 framework in {xcframework}, "
            f"found {len(matches)}"
        )
    return matches[0]


def executable_for_framework(framework: pathlib.Path) -> pathlib.Path:
    info = read_plist(framework / "Info.plist")
    executable_name = info.get("CFBundleExecutable")
    if not isinstance(executable_name, str) or not _SAFE_EXECUTABLE.fullmatch(executable_name):
        fail(f"framework has an invalid CFBundleExecutable: {framework}")
    executable = framework / executable_name
    if not executable.is_file() or executable.is_symlink():
        fail(f"framework executable is missing or unsafe: {executable}")
    return executable


def validate_macho_ios_arm64(executable: pathlib.Path) -> None:
    if sys.platform != "darwin":
        fail("provider Mach-O validation requires macOS/Xcode")

    lipo = subprocess.run(
        ["xcrun", "lipo", "-archs", str(executable)],
        check=False,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if lipo.returncode != 0:
        fail(f"unable to inspect architectures in {executable}: {lipo.stderr.strip()}")
    architectures = set(lipo.stdout.split())
    if "arm64" not in architectures:
        fail(f"provider does not contain arm64: {executable}")

    # arm64 is shared by iOS device and Apple-Silicon simulator, so verify the
    # Mach-O build-version platform as well. vtool is part of modern Xcode.
    vtool = subprocess.run(
        ["xcrun", "vtool", "-show-build", str(executable)],
        check=False,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if vtool.returncode != 0:
        fail(f"unable to inspect build platform in {executable}: {vtool.stderr.strip()}")
    platform_lines = [line.strip().lower() for line in vtool.stdout.splitlines()]
    if not any(line == "platform ios" or line.endswith(" platform ios") for line in platform_lines):
        fail(f"provider is not an iOS-device binary: {executable}")


def exported_symbols(executable: pathlib.Path) -> set[str]:
    nm = subprocess.run(
        ["xcrun", "nm", "-gjU", str(executable)],
        check=False,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if nm.returncode != 0:
        fail(f"unable to inspect exported symbols in {executable}: {nm.stderr.strip()}")
    result: set[str] = set()
    for raw in nm.stdout.splitlines():
        symbol = raw.strip()
        if not symbol:
            continue
        if symbol.startswith("_"):
            symbol = symbol[1:]
        result.add(symbol)
    return result


def validate_provider_exports(provider: str, executable: pathlib.Path) -> None:
    required = _REQUIRED_PROVIDER_SYMBOLS[provider]
    exports = exported_symbols(executable)
    missing = sorted(required - exports)
    if missing:
        fail(
            f"{provider}: provider binary is missing required export(s): "
            + ", ".join(missing)
        )


def resolve_artifact(provider: str, source: pathlib.Path) -> FrameworkArtifact:
    source = source.resolve()
    if source.suffix == ".xcframework" and source.is_dir():
        framework = select_xcframework_slice(source)
    elif source.suffix == ".framework" and source.is_dir():
        framework = source
    else:
        fail(f"{provider}: expected .framework or .xcframework: {source}")

    directory_size(framework)
    executable = executable_for_framework(framework)
    validate_macho_ios_arm64(executable)
    validate_provider_exports(provider, executable)
    return FrameworkArtifact(provider, source, framework, executable)


def copy_framework(artifact: FrameworkArtifact, runner: pathlib.Path) -> pathlib.Path:
    canonical = _PROVIDER_NAMES[artifact.provider]
    frameworks = runner / "Frameworks"
    if not runner.is_dir() or runner.suffix != ".appex":
        fail(f"runner is not an .appex bundle: {runner}")
    frameworks.mkdir(parents=True, exist_ok=True)

    destination = frameworks / f"{canonical}.framework"
    temporary_root = pathlib.Path(tempfile.mkdtemp(prefix=f".mosaic-{canonical}-", dir=frameworks))
    temporary = temporary_root / destination.name
    try:
        shutil.copytree(
            artifact.framework,
            temporary,
            symlinks=False,
            ignore_dangling_symlinks=True,
        )
        copied_executable = executable_for_framework(temporary)
        validate_macho_ios_arm64(copied_executable)
        validate_provider_exports(artifact.provider, copied_executable)
        if destination.exists():
            if destination.is_symlink() or not destination.is_dir():
                fail(f"unsafe existing provider destination: {destination}")
            shutil.rmtree(destination)
        temporary.replace(destination)
    finally:
        shutil.rmtree(temporary_root, ignore_errors=True)
    return destination


def parse_provider_argument(value: str) -> tuple[str, pathlib.Path]:
    if "=" not in value:
        fail("--provider must use NAME=/path/to/framework syntax")
    name, path = value.split("=", 1)
    name = name.strip().lower()
    if name not in _PROVIDER_NAMES:
        fail(f"unsupported provider {name!r}; choose from {', '.join(sorted(_PROVIDER_NAMES))}")
    if not path:
        fail(f"{name}: provider path is empty")
    return name, pathlib.Path(path)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Stage validated graphics provider frameworks into Mosaic AOT runners"
    )
    parser.add_argument(
        "--provider",
        action="append",
        default=[],
        metavar="NAME=PATH",
        help="ANGLE, MoltenVK or Dawn framework/XCFramework; may be repeated",
    )
    parser.add_argument(
        "--runner",
        action="append",
        type=pathlib.Path,
        default=[],
        help="AOT .appex bundle to receive providers; may be repeated",
    )
    return parser


def main() -> int:
    args = build_parser().parse_args()
    try:
        if not args.provider:
            fail("at least one --provider is required")
        if not args.runner:
            fail("at least one --runner is required")

        parsed: dict[str, pathlib.Path] = {}
        for raw in args.provider:
            name, path = parse_provider_argument(raw)
            if name in parsed:
                fail(f"duplicate provider: {name}")
            parsed[name] = path

        artifacts = {name: resolve_artifact(name, path) for name, path in parsed.items()}
        for runner_raw in args.runner:
            runner = runner_raw.resolve()
            for name in sorted(artifacts):
                destination = copy_framework(artifacts[name], runner)
                print(f"{runner.name}: staged {name} -> {destination}", file=sys.stderr)
    except (OSError, RuntimeError, ValueError) as error:
        print(f"graphics provider staging failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
