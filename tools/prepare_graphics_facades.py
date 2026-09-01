#!/usr/bin/env python3
#
# Mosaic — generated graphics facade preparation
# Copyright (C) 2026 Mosaic contributors.
# SPDX-License-Identifier: AGPL-3.0-only
#
# Consumes already-materialized, locked dependency checkouts and generates
# guest-facing ABI facades. This tool never performs network access.

from __future__ import annotations

import argparse
import json
import pathlib
import subprocess
import sys
from dataclasses import dataclass
from typing import NoReturn


@dataclass(frozen=True)
class MaterializedDependency:
    name: str
    revision: str
    path: pathlib.Path


def fail(message: str) -> NoReturn:
    raise RuntimeError(message)


def run(arguments: list[str], cwd: pathlib.Path) -> None:
    process = subprocess.run(
        arguments,
        cwd=str(cwd),
        check=False,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if process.returncode != 0:
        detail = process.stderr.strip() or process.stdout.strip() or "command failed"
        fail(f"{' '.join(arguments)}: {detail}")


def load_state(path: pathlib.Path) -> dict[str, MaterializedDependency]:
    document = json.loads(path.read_text(encoding="utf-8"))
    if document.get("format") != 1:
        fail(f"unsupported dependency state format in {path}")
    raw_dependencies = document.get("dependencies")
    if not isinstance(raw_dependencies, list) or len(raw_dependencies) > 32:
        fail(f"invalid dependency state in {path}")

    result: dict[str, MaterializedDependency] = {}
    for raw in raw_dependencies:
        if not isinstance(raw, dict):
            fail("dependency state contains a non-object entry")
        name = str(raw.get("name", ""))
        revision = str(raw.get("revision", "")).lower()
        dependency_path = pathlib.Path(str(raw.get("path", ""))).resolve()
        if not name or not revision or name in result:
            fail("dependency state contains an invalid or duplicate entry")
        if not dependency_path.is_dir():
            fail(f"{name}: materialized path does not exist: {dependency_path}")
        result[name] = MaterializedDependency(name, revision, dependency_path)
    return result


def verify_head(dependency: MaterializedDependency) -> None:
    process = subprocess.run(
        ["git", "rev-parse", "HEAD"],
        cwd=str(dependency.path),
        check=False,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if process.returncode != 0 or process.stdout.strip().lower() != dependency.revision:
        fail(f"{dependency.name}: checkout changed after bootstrap")


def generate_webgpu(
    root: pathlib.Path,
    dependencies: dict[str, MaterializedDependency],
    output: pathlib.Path,
) -> dict[str, str]:
    dependency = dependencies.get("webgpu_headers")
    if dependency is None:
        fail("webgpu_headers was not materialized; bootstrap it before preparing MWG")
    verify_head(dependency)

    header = dependency.path / "webgpu.h"
    if not header.is_file():
        fail(f"webgpu_headers checkout has no webgpu.h: {header}")

    output.mkdir(parents=True, exist_ok=True)
    targets = output / "MosaicWebGPUGeneratedTargets.c"
    trampolines = output / "MosaicWebGPUGeneratedTrampolines.S"
    run(
        [
            sys.executable,
            str(root / "tools/generate_graphics_abi.py"),
            "webgpu",
            "--header",
            str(header),
            "--lock",
            str(root / "src/graphics/abi/graphics-abi.lock"),
            "--out-asm",
            str(trampolines),
            "--out-c",
            str(targets),
        ],
        cwd=root,
    )
    if targets.stat().st_size == 0 or trampolines.stat().st_size == 0:
        fail("WebGPU generator produced an empty output")
    return {
        "dependency": dependency.name,
        "revision": dependency.revision,
        "header": str(header),
        "targets": str(targets),
        "trampolines": str(trampolines),
    }


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Generate Mosaic graphics facades from verified local dependencies"
    )
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path.cwd(),
        help="Mosaic repository root",
    )
    parser.add_argument(
        "--dependency-state",
        type=pathlib.Path,
        default=pathlib.Path(".build/graphics-deps/state.json"),
    )
    parser.add_argument(
        "--output",
        type=pathlib.Path,
        default=pathlib.Path("ios/MosaicAOT/.build/generated-graphics"),
    )
    parser.add_argument(
        "--webgpu",
        action="store_true",
        help="prepare the MWG WebGPU facade",
    )
    return parser


def main() -> int:
    args = build_parser().parse_args()
    try:
        root = args.root.resolve()
        state_path = args.dependency_state
        if not state_path.is_absolute():
            state_path = root / state_path
        output = args.output
        if not output.is_absolute():
            output = root / output
        dependencies = load_state(state_path)

        requested = args.webgpu
        if not requested:
            fail("no facade selected; pass --webgpu")

        manifest: dict[str, object] = {"format": 1, "facades": {}}
        if args.webgpu:
            manifest["facades"]["webgpu"] = generate_webgpu(root, dependencies, output)

        target = output / "manifest.json"
        temporary = target.with_suffix(".json.tmp")
        temporary.write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n", encoding="utf-8")
        temporary.replace(target)
        print(f"graphics facades prepared: {target}", file=sys.stderr)
    except (OSError, RuntimeError, ValueError, json.JSONDecodeError) as error:
        print(f"graphics facade preparation failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
