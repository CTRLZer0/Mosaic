#!/usr/bin/env python3
"""Offline contracts for bootstrap runtime-provider bundle staging."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import io
from pathlib import Path
import tempfile
import unittest
from unittest import mock
import zipfile


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location(
    "stage_runtime_providers", ROOT / "scripts" / "stage_runtime_providers.py"
)
assert SPEC is not None and SPEC.loader is not None
staging = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(staging)


def package_archive(entry: str, *, malicious: bool = False) -> bytes:
    output = io.BytesIO()
    with zipfile.ZipFile(output, "w") as archive:
        info = zipfile.ZipInfo("../escape" if malicious else entry)
        info.external_attr = (0o100755 << 16)
        archive.writestr(info, b"provider")
    return output.getvalue()


class RuntimeProviderStagingContracts(unittest.TestCase):
    def test_catalog_workflow_publishes_every_bootstrap_provider(self) -> None:
        workflow = (ROOT / ".github" / "workflows" / "runtime-catalog.yml").read_text()
        expected = {
            "org.mosaic.runtime.curl": "curl.manifest",
            "org.mosaic.runtime.posix-tools": "posix-tools.manifest",
            "org.mosaic.runtime.posix-shell": "posix-shell.manifest",
            "org.mosaic.runtime.archive-tools": "archive-tools.manifest",
        }
        self.assertEqual(set(staging.DEFAULT_PACKAGE_IDS), set(expected))
        for package_id, manifest in expected.items():
            self.assertIn(f"--package-id {package_id}", workflow)
            self.assertIn(f".build/runtime-catalog/{manifest}", workflow)

    def test_stages_verified_bootstrap_packages(self) -> None:
        catalog_url = "https://packages.example/catalog.txt"
        catalog_lines = ["catalog_schema=1"]
        downloads: dict[str, bytes] = {}
        for index, package_id in enumerate(staging.DEFAULT_PACKAGE_IDS):
            manifest_url = f"https://packages.example/{index}.manifest"
            artifact_url = f"https://packages.example/{index}.zip"
            entry = "lib/Provider.dylib"
            artifact = package_archive(entry)
            manifest = "\n".join(
                (
                    "schema=1",
                    f"id={package_id}",
                    "version=1.0.0",
                    "bootstrap=true",
                    "[[artifact]]",
                    "platform=ios",
                    "arch=arm64",
                    f"url={artifact_url}",
                    f"sha256={hashlib.sha256(artifact).hexdigest()}",
                    f"entry={entry}",
                    f"size={len(artifact)}",
                    "",
                )
            ).encode()
            catalog_lines.append(f"manifest={manifest_url}")
            downloads[manifest_url] = manifest
            downloads[artifact_url] = artifact
        downloads[catalog_url] = ("\n".join(catalog_lines) + "\n").encode()

        def fake_download(url: str, limit: int) -> bytes:
            data = downloads[url]
            self.assertLessEqual(len(data), limit)
            return data

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            host_app = root / "Mosaic.app"
            host_app.mkdir()
            args = argparse.Namespace(
                host_app=host_app,
                catalog_url=catalog_url,
                cache_dir=root / "cache",
                metadata_cache_ttl=0,
                package_id=None,
            )
            with mock.patch.object(staging, "download", side_effect=fake_download):
                staging.stage(args)
            for package_id in staging.DEFAULT_PACKAGE_IDS:
                package_root = host_app / "Mosaic" / "RuntimeProviders" / package_id
                self.assertEqual((package_root / "lib" / "Provider.dylib").read_bytes(), b"provider")
                self.assertIn(f"id={package_id}", (package_root / "manifest.txt").read_text())

    def test_rejects_zip_path_traversal(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            archive = root / "malicious.zip"
            archive.write_bytes(package_archive("ignored", malicious=True))
            with self.assertRaises(staging.StagingError):
                staging.safe_extract(archive, root / "package", "lib/Provider.dylib")
            self.assertFalse((root / "escape").exists())


if __name__ == "__main__":
    unittest.main()
