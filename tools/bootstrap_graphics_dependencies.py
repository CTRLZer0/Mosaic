#!/usr/bin/env python3
#
# Mosaic — graphics dependency bootstrap
# Copyright (C) 2026 Mosaic contributors.
# SPDX-License-Identifier: AGPL-3.0-only
#
# Materializes permissively licensed graphics providers/tooling at exact locked
# revisions. This is a developer/build-time tool only: Mosaic runtime builds do
# not perform network access or mutate dependency checkouts.

from __future__ import annotations

import argparse
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tomllib
from dataclasses import dataclass
from typing import NoReturn


_NAME_RE = re.compile(r"^[a-z0-9_]{1,64}$")
_REF_RE = re.compile(r"^[A-Za-z0-9._/-]{1,128}$")
_REVISION_RE = re.compile(r"^[0-9a-f]{40}$")
_ALLOWED_REPOSITORY_PREFIX = "https://github.com/"
_MAX_DEPENDENCIES = 32


@dataclass(frozen=True)
class Dependency:
    name: str
    repository: str
    ref: str
    revision: str
    license: str
    license_file: str
    role: str
    integration: str
    required: bool


def fail(message: str) -> NoReturn:
    raise RuntimeError(message)


def run(arguments: list[str], cwd: pathlib.Path | None = None) -> str:
    process = subprocess.run(
        arguments,
        cwd=str(cwd) if cwd is not None else None,
        check=False,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if process.returncode != 0:
        detail = process.stderr.strip() or process.stdout.strip() or "command failed"
        fail(f"{' '.join(arguments)}: {detail}")
    return process.stdout.strip()


def try_run(arguments: list[str], cwd: pathlib.Path | None = None) -> bool:
    process = subprocess.run(
        arguments,
        cwd=str(cwd) if cwd is not None else None,
        check=False,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        text=False,
    )
    return process.returncode == 0


def load_dependencies(lock_path: pathlib.Path) -> list[Dependency]:
    with lock_path.open("rb") as stream:
        document = tomllib.load(stream)
    if len(document) > _MAX_DEPENDENCIES:
        fail(f"dependency lock exceeds {_MAX_DEPENDENCIES} entries")

    result: list[Dependency] = []
    for name, raw in document.items():
        if not isinstance(raw, dict):
            fail(f"[{name}] must be a table")
        if not _NAME_RE.fullmatch(name):
            fail(f"invalid dependency name: {name!r}")
        repository = str(raw.get("repository", ""))
        ref = str(raw.get("ref", ""))
        revision = str(raw.get("revision", "")).lower()
        license_file = str(raw.get("license_file", ""))
        if not repository.startswith(_ALLOWED_REPOSITORY_PREFIX) or not repository.endswith(".git"):
            fail(f"{name}: repository must be an HTTPS GitHub .git URL")
        if not ref or not _REF_RE.fullmatch(ref) or ref.startswith("-") or ".." in ref.split("/"):
            fail(f"{name}: invalid source ref")
        if not _REVISION_RE.fullmatch(revision):
            fail(f"{name}: revision must be a full 40-character Git SHA")
        license_path = pathlib.PurePosixPath(license_file)
        if not license_file or license_path.is_absolute() or ".." in license_path.parts:
            fail(f"{name}: invalid license_file path")
        result.append(
            Dependency(
                name=name,
                repository=repository,
                ref=ref,
                revision=revision,
                license=str(raw.get("license", "unknown")),
                license_file=license_file,
                role=str(raw.get("role", "")),
                integration=str(raw.get("integration", "source")),
                required=bool(raw.get("required", False)),
            )
        )
    return result


def safe_destination(root: pathlib.Path, name: str) -> pathlib.Path:
    destination = root / name
    resolved_root = root.resolve()
    resolved_parent = destination.parent.resolve()
    if resolved_parent != resolved_root:
        fail(f"unsafe dependency destination for {name}")
    return destination


def git_head(path: pathlib.Path) -> str | None:
    if not (path / ".git").exists():
        return None
    try:
        return run(["git", "rev-parse", "HEAD"], cwd=path).lower()
    except RuntimeError:
        return None


def verify_checkout(dependency: Dependency, destination: pathlib.Path) -> None:
    head = git_head(destination)
    if head != dependency.revision:
        fail(
            f"{dependency.name}: checkout is {head or 'invalid'}, expected {dependency.revision}"
        )
    license_path = destination / pathlib.PurePosixPath(dependency.license_file)
    if not license_path.is_file() or license_path.stat().st_size == 0:
        fail(
            f"{dependency.name}: required license file is missing: {dependency.license_file}"
        )


def fetch_locked_revision(dependency: Dependency, destination: pathlib.Path) -> None:
    exact_fetch = [
        "git",
        "-c",
        "protocol.version=2",
        "fetch",
        "--quiet",
        "--depth",
        "1",
        "--no-tags",
        "origin",
        dependency.revision,
    ]
    if try_run(exact_fetch, cwd=destination):
        fetched = run(["git", "rev-parse", "FETCH_HEAD"], cwd=destination).lower()
        if fetched == dependency.revision:
            return
        fail(
            f"{dependency.name}: exact fetch returned {fetched}, expected {dependency.revision}"
        )

    # Some Git servers refuse object-id wants even for a reachable commit. The
    # named ref is only a transport fallback: accept it exclusively when its
    # fetched tip is still the immutable revision recorded in the lock file.
    run(
        [
            "git",
            "-c",
            "protocol.version=2",
            "fetch",
            "--quiet",
            "--depth",
            "1",
            "--no-tags",
            "origin",
            dependency.ref,
        ],
        cwd=destination,
    )
    fetched = run(["git", "rev-parse", "FETCH_HEAD"], cwd=destination).lower()
    if fetched != dependency.revision:
        fail(
            f"{dependency.name}: source ref {dependency.ref!r} moved to {fetched}; "
            f"the locked revision {dependency.revision} was not fetched"
        )


def materialize(dependency: Dependency, root: pathlib.Path, offline: bool, reset: bool) -> pathlib.Path:
    destination = safe_destination(root, dependency.name)
    current = git_head(destination)
    if current == dependency.revision:
        verify_checkout(dependency, destination)
        return destination

    if offline:
        fail(
            f"{dependency.name}: exact checkout is not present in offline mode "
            f"(expected {dependency.revision})"
        )

    if destination.exists():
        if not reset:
            fail(
                f"{dependency.name}: destination already exists at a different revision; "
                "use --reset to replace only this locked dependency checkout"
            )
        shutil.rmtree(destination)

    destination.mkdir(parents=True, exist_ok=False)
    try:
        run(["git", "init", "--quiet"], cwd=destination)
        run(["git", "remote", "add", "origin", dependency.repository], cwd=destination)
        fetch_locked_revision(dependency, destination)
        run(["git", "checkout", "--quiet", "--detach", "FETCH_HEAD"], cwd=destination)
        verify_checkout(dependency, destination)
    except Exception:
        shutil.rmtree(destination, ignore_errors=True)
        raise
    return destination


def write_state(root: pathlib.Path, materialized: list[tuple[Dependency, pathlib.Path]]) -> None:
    document = {
        "format": 1,
        "dependencies": [
            {
                "name": dependency.name,
                "repository": dependency.repository,
                "ref": dependency.ref,
                "revision": dependency.revision,
                "license": dependency.license,
                "license_file": dependency.license_file,
                "role": dependency.role,
                "integration": dependency.integration,
                "path": str(path.resolve()),
            }
            for dependency, path in materialized
        ],
    }
    target = root / "state.json"
    temporary = target.with_suffix(".json.tmp")
    temporary.write_text(json.dumps(document, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    temporary.replace(target)


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Materialize Mosaic graphics dependencies at locked Git revisions"
    )
    parser.add_argument(
        "--lock",
        type=pathlib.Path,
        default=pathlib.Path("src/graphics/abi/graphics-dependencies.lock"),
    )
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(".build/graphics-deps"),
    )
    parser.add_argument(
        "--only",
        action="append",
        default=[],
        help="materialize only this dependency; may be repeated",
    )
    parser.add_argument("--offline", action="store_true", help="verify existing checkouts only")
    parser.add_argument(
        "--reset",
        action="store_true",
        help="replace an existing dependency checkout when its revision differs",
    )
    return parser


def main() -> int:
    args = build_parser().parse_args()
    try:
        dependencies = load_dependencies(args.lock)
        selected = set(args.only)
        known = {dependency.name for dependency in dependencies}
        unknown = selected - known
        if unknown:
            fail("unknown dependency name(s): " + ", ".join(sorted(unknown)))
        if selected:
            dependencies = [dependency for dependency in dependencies if dependency.name in selected]

        root = args.root
        root.mkdir(parents=True, exist_ok=True)
        materialized: list[tuple[Dependency, pathlib.Path]] = []
        for dependency in dependencies:
            path = materialize(dependency, root, args.offline, args.reset)
            materialized.append((dependency, path))
            print(
                f"{dependency.name}: {dependency.revision[:12]} "
                f"[{dependency.license}] -> {path}",
                file=sys.stderr,
            )
        write_state(root, materialized)
    except (OSError, RuntimeError, tomllib.TOMLDecodeError) as error:
        print(f"graphics dependency bootstrap failed: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
