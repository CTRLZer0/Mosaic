#!/usr/bin/env python3
"""Offline contracts for Qt QPA facade embedding in the real iOS .app."""

from __future__ import annotations

import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location(
    "stage_qt_qpa_bundle", ROOT / "scripts" / "stage_qt_qpa_bundle.py"
)
assert SPEC is not None and SPEC.loader is not None
staging = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(staging)


def write_arm64_dylib(path: Path) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run(
        ["clang", "-dynamiclib", "-arch", "arm64", "-o", str(path), "-x", "c", "-"],
        input=b"int mosaic_qpa_contract = 1;\n",
        check=True,
    )


def write_package(root: Path, family: str = "6.8") -> Path:
    package = root / "MosaicQtQPA"
    payload = package / family / "platforms" / "libqmosaic.dylib"
    write_arm64_dylib(payload)
    manifest = {
        "schema": 1,
        "policy": "exact-minor-private-abi",
        "supported_families": ["6.8"],
        "built_families": [family],
        "artifacts": [
            {
                "family": family,
                "path": f"MosaicQtQPA/{family}/platforms/libqmosaic.dylib",
                "sha256": staging.sha256(payload),
            }
        ],
    }
    (package / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
    return package


class QtQpaBundleStagingContracts(unittest.TestCase):
    def test_stages_into_ios_bundle_root(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            package = write_package(root)
            application = root / "MosaicMobile.app"
            application.mkdir()
            families = staging.stage(package, application)
            self.assertEqual(families, ["6.8"])
            self.assertTrue(
                (application / "MosaicQtQPA" / "6.8" / "platforms" / "libqmosaic.dylib").is_file()
            )
            self.assertFalse((application / "Resources" / "MosaicQtQPA").exists())

    def test_prefers_xcode_target_build_dir(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            package = write_package(root)
            ghost = root / "Debug${EFFECTIVE_PLATFORM_NAME}" / "MosaicMobile.app"
            real_app = root / "Debug-iphoneos" / "MosaicMobile.app"
            ghost.mkdir(parents=True)
            real_app.mkdir(parents=True)
            previous = os.environ.get("TARGET_BUILD_DIR")
            wrapper = os.environ.get("WRAPPER_NAME")
            os.environ["TARGET_BUILD_DIR"] = str(real_app.parent)
            os.environ["WRAPPER_NAME"] = "MosaicMobile.app"
            try:
                staging.stage(package, ghost)
            finally:
                if previous is None:
                    del os.environ["TARGET_BUILD_DIR"]
                else:
                    os.environ["TARGET_BUILD_DIR"] = previous
                if wrapper is None:
                    os.environ.pop("WRAPPER_NAME", None)
                else:
                    os.environ["WRAPPER_NAME"] = wrapper
            self.assertTrue(
                (real_app / "MosaicQtQPA" / "6.8" / "platforms" / "libqmosaic.dylib").is_file()
            )
            self.assertFalse((ghost / "MosaicQtQPA").exists())
            self.assertFalse((ghost / "Resources").exists())

    def test_rejects_unexpanded_effective_platform_name(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            ghost = root / "Debug${EFFECTIVE_PLATFORM_NAME}" / "MosaicMobile.app"
            previous_build = os.environ.pop("TARGET_BUILD_DIR", None)
            previous_wrapper = os.environ.pop("WRAPPER_NAME", None)
            previous_effective = os.environ.pop("EFFECTIVE_PLATFORM_NAME", None)
            try:
                with self.assertRaises(RuntimeError) as raised:
                    staging.resolve_application_bundle(ghost)
                self.assertIn("EFFECTIVE_PLATFORM_NAME", str(raised.exception))
            finally:
                if previous_build is not None:
                    os.environ["TARGET_BUILD_DIR"] = previous_build
                if previous_wrapper is not None:
                    os.environ["WRAPPER_NAME"] = previous_wrapper
                if previous_effective is not None:
                    os.environ["EFFECTIVE_PLATFORM_NAME"] = previous_effective
            self.assertFalse(ghost.exists())

    def test_rejects_hash_mismatch(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            package = write_package(root)
            payload = package / "6.8" / "platforms" / "libqmosaic.dylib"
            manifest = json.loads((package / "manifest.json").read_text(encoding="utf-8"))
            manifest["artifacts"][0]["sha256"] = hashlib.sha256(b"tampered").hexdigest()
            (package / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
            with self.assertRaises(RuntimeError) as raised:
                staging.validate_package(package)
            self.assertIn("hash", str(raised.exception))
            self.assertTrue(payload.is_file())

    def test_mobile_packaging_refreshes_qpa_before_reusing_host(self) -> None:
        script = (ROOT / "scripts" / "build_mobile_host.sh").read_text(encoding="utf-8")
        refresh = 'cmake --build "$IOS_BUILD_DIR" \\\n    --target mosaic_qt_qpa_facades \\\n    --config "$CONFIGURATION"'
        self.assertIn(refresh, script)
        refresh_offset = script.index(refresh)
        skip_offset = script.index('if [ "${MOSAIC_SKIP_HOST_BUILD:-0}" = "1" ]')
        self.assertLess(
            refresh_offset,
            skip_offset,
            "the exact-minor QPA package must be refreshed before a cached host is reused",
        )


if __name__ == "__main__":
    unittest.main()
