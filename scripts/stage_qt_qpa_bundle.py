#!/usr/bin/env python3
"""Stage and verify generated Qt QPA facades in the real application bundle."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def resolve_application_bundle(fallback: Path) -> Path:
    """Resolve the .app that Xcode is actually building.

    The Xcode CMake generator expands TARGET_BUNDLE_DIR to a path that still
    contains a literal ${EFFECTIVE_PLATFORM_NAME}. Creating that ghost folder
    silently ships an empty iOS bundle. Prefer Xcode's real environment, then
    substitute the platform suffix, and never write an unexpanded path.
    """
    target_build_dir = os.environ.get("TARGET_BUILD_DIR")
    wrapper_name = os.environ.get("WRAPPER_NAME")
    if target_build_dir and wrapper_name:
        return Path(target_build_dir) / wrapper_name

    effective = os.environ.get("EFFECTIVE_PLATFORM_NAME", "")
    text = str(fallback)
    if "${EFFECTIVE_PLATFORM_NAME}" in text or "$(EFFECTIVE_PLATFORM_NAME)" in text:
        if not effective:
            raise RuntimeError(
                "application path contains unexpanded EFFECTIVE_PLATFORM_NAME; "
                "Xcode TARGET_BUILD_DIR/WRAPPER_NAME are required"
            )
        text = text.replace("${EFFECTIVE_PLATFORM_NAME}", effective)
        text = text.replace("$(EFFECTIVE_PLATFORM_NAME)", effective)
        fallback = Path(text)

    resolved = str(fallback)
    if "${" in resolved or "$(" in resolved:
        raise RuntimeError(f"application path is not expanded: {fallback}")
    return fallback


def validate_package(root: Path) -> list[str]:
    manifest_path = root / "manifest.json"
    if not manifest_path.is_file():
        raise RuntimeError(f"Qt QPA manifest is missing: {manifest_path}")
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    artifacts = manifest.get("artifacts")
    if not isinstance(artifacts, list) or not artifacts:
        raise RuntimeError("Qt QPA package contains no compiled facades")

    schema = manifest.get("schema")
    if schema not in (1, 2):
        raise RuntimeError(f"unsupported Qt QPA manifest schema: {schema}")
    if schema == 2 and manifest.get("policy") != "exact-version-feature-fingerprint":
        raise RuntimeError("Qt QPA schema 2 requires exact-version-feature-fingerprint policy")

    families: list[str] = []
    for artifact in artifacts:
        family = artifact.get("family")
        relative = artifact.get("path")
        expected_hash = artifact.get("sha256")
        if not isinstance(family, str) or not isinstance(relative, str):
            raise RuntimeError("Qt QPA manifest artifact is missing family/path")
        if schema == 2:
            if not isinstance(artifact.get("qt_version"), str) or not isinstance(artifact.get("profile"), str):
                raise RuntimeError("Qt QPA schema 2 artifact is missing qt_version/profile")
            disabled = artifact.get("disabled_features")
            if not isinstance(disabled, list) or not all(isinstance(value, str) for value in disabled):
                raise RuntimeError("Qt QPA schema 2 artifact has invalid disabled_features")
        try:
            payload_relative = PurePosixPath(relative).relative_to("MosaicQtQPA")
        except ValueError as error:
            raise RuntimeError(f"Qt QPA artifact escapes package root: {relative}") from error
        payload = root / payload_relative
        if not payload.is_file():
            raise RuntimeError(f"Qt QPA {family} facade is missing: {payload}")
        if isinstance(expected_hash, str) and sha256(payload) != expected_hash:
            raise RuntimeError(f"Qt QPA {family} facade hash does not match manifest")
        description = subprocess.check_output(["/usr/bin/file", "-b", str(payload)], text=True)
        if "Mach-O" not in description or "arm64" not in description:
            raise RuntimeError(
                f"Qt QPA {family} facade is not an arm64 Mach-O: {description.strip()}"
            )
        if family not in families:
            families.append(family)
    return families


def stage(package: Path, application: Path) -> list[str]:
    families = validate_package(package)
    application = resolve_application_bundle(application).resolve()
    if not application.is_dir():
        raise RuntimeError(f"application bundle is missing: {application}")

    # iOS resourceURL is the .app root. A macOS-style Resources/ folder would
    # hide the facades from PackagedFacadeForFamily and stage 0 replacements.
    destination = application / "MosaicQtQPA"
    if destination.exists():
        shutil.rmtree(destination)
    shutil.copytree(package, destination)
    staged_families = validate_package(destination)
    if staged_families != families:
        raise RuntimeError("staged Qt QPA package does not match source manifest")
    print(f"Qt QPA embedded in {application}: {', '.join(families)}")
    return staged_families


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--package", required=True, type=Path)
    parser.add_argument("--app", required=True, type=Path)
    args = parser.parse_args()
    stage(args.package.resolve(), args.app)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
