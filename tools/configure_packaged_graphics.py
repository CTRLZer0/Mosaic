#!/usr/bin/env python3
#
# Mosaic — packaged graphics readiness verifier
# Copyright (C) 2026 Mosaic contributors.
# SPDX-License-Identifier: AGPL-3.0-only
#
# Verifies the actual guest-facing graphics facades and providers embedded in
# every AOT runner, then records only proven capabilities in the host Info.plist.
# The mobile host converts these signed package facts into runtime policy before
# any guest Mach-O install-name rewrite is attempted.

from __future__ import annotations

import argparse
import json
import pathlib
import plistlib
import subprocess
import sys
from typing import NoReturn


_WEBGPU_FACADE_EXPORTS = {
    "wgpuCreateInstance",
    "MOSAICWebGPUGeneratedABIVersion",
    "MOSAICWebGPUGeneratedSymbolCount",
    "MOSAICWebGPUTargets",
}
_WEBGPU_PROVIDER_EXPORTS = {"wgpuCreateInstance"}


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


def write_plist(path: pathlib.Path, value: dict) -> None:
    temporary = path.with_name(path.name + ".mosaic.tmp")
    with temporary.open("wb") as stream:
        plistlib.dump(value, stream, fmt=plistlib.FMT_XML, sort_keys=True)
    temporary.replace(path)


def framework_executable(framework: pathlib.Path) -> pathlib.Path | None:
    info_path = framework / "Info.plist"
    if not info_path.is_file():
        return None
    info = read_plist(info_path)
    executable_name = info.get("CFBundleExecutable")
    if not isinstance(executable_name, str) or not executable_name:
        return None
    executable = framework / executable_name
    return executable if executable.is_file() and not executable.is_symlink() else None


def exported_symbols(executable: pathlib.Path) -> set[str]:
    if sys.platform != "darwin":
        fail("packaged graphics verification requires macOS/Xcode")
    nm = subprocess.run(
        ["xcrun", "nm", "-gjU", str(executable)],
        check=False,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if nm.returncode != 0:
        fail(f"unable to inspect exported symbols in {executable}: {nm.stderr.strip()}")
    symbols: set[str] = set()
    for raw in nm.stdout.splitlines():
        symbol = raw.strip()
        if not symbol:
            continue
        if symbol.startswith("_"):
            symbol = symbol[1:]
        symbols.add(symbol)
    return symbols


def has_exports(framework: pathlib.Path, required: set[str]) -> bool:
    executable = framework_executable(framework)
    if executable is None:
        return False
    return required.issubset(exported_symbols(executable))


def runner_webgpu_status(runner: pathlib.Path) -> dict:
    frameworks = runner / "Frameworks"
    mwg = frameworks / "MWG.framework"
    dawn = frameworks / "Dawn.framework"
    facade_ready = mwg.is_dir() and has_exports(mwg, _WEBGPU_FACADE_EXPORTS)
    provider_ready = dawn.is_dir() and has_exports(dawn, _WEBGPU_PROVIDER_EXPORTS)
    return {
        "runner": runner.name,
        "facade_ready": facade_ready,
        "provider_ready": provider_ready,
        "ready": facade_ready and provider_ready,
    }


def configure_host(host_app: pathlib.Path, runner_paths: list[pathlib.Path]) -> dict:
    if not host_app.is_dir() or host_app.suffix != ".app":
        fail(f"host is not an .app bundle: {host_app}")
    if not runner_paths:
        fail("at least one runner is required")

    statuses: list[dict] = []
    for runner in runner_paths:
        if not runner.is_dir() or runner.suffix != ".appex":
            fail(f"runner is not an .appex bundle: {runner}")
        statuses.append(runner_webgpu_status(runner))

    webgpu_ready = all(status["ready"] for status in statuses)
    info_path = host_app / "Info.plist"
    info = read_plist(info_path)
    if webgpu_ready:
        info["MosaicWebGPUFacadeReady"] = True
    else:
        info.pop("MosaicWebGPUFacadeReady", None)
    write_plist(info_path, info)

    diagnostics = {
        "format": 1,
        "webgpu_ready": webgpu_ready,
        "runners": statuses,
    }
    mosaic_directory = host_app / "Mosaic"
    mosaic_directory.mkdir(parents=True, exist_ok=True)
    diagnostics_path = mosaic_directory / "graphics-readiness.json"
    temporary = diagnostics_path.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(diagnostics, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    temporary.replace(diagnostics_path)
    return diagnostics


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Verify packaged Mosaic graphics capabilities and gate host routing"
    )
    parser.add_argument("--host-app", required=True, type=pathlib.Path)
    parser.add_argument("--runner", action="append", default=[], type=pathlib.Path)
    return parser


def main() -> int:
    args = build_parser().parse_args()
    try:
        result = configure_host(args.host_app.resolve(), [path.resolve() for path in args.runner])
        print(
            "packaged graphics: WebGPU " + ("ready" if result["webgpu_ready"] else "disabled"),
            file=sys.stderr,
        )
        for status in result["runners"]:
            print(
                f"  {status['runner']}: facade={int(status['facade_ready'])} "
                f"provider={int(status['provider_ready'])}",
                file=sys.stderr,
            )
    except (OSError, RuntimeError, ValueError) as error:
        print(f"packaged graphics verification failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
