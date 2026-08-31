#!/usr/bin/env python3
# Mosaic — File Provider/VFS contract verifier.
# Copyright (C) 2026 Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: prevents VFS sandbox, packaging and read-only boundary regressions.
# Changelog:
# - 2026-08-31 — follow the modular mobile-host source layout.
# - 2026-08-29 — verify the principal placeholder implementation uses Apple's URL/item contract.
# - 2026-08-29 — initial Mosaic Drive contract verifier.

from __future__ import annotations

import argparse
import plistlib
from pathlib import Path
import sys

VFS_GROUP = "group.dev.mosaic.vfs"
PROVIDER_BUNDLE = "dev.mosaic.Mobile.FileProvider"
PROVIDER_PRINCIPAL = "MosaicFileProviderSafeExtension"


def fail(message: str) -> None:
    raise RuntimeError(message)


def text(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8")
    except OSError as exc:
        fail(f"cannot read {path}: {exc}")


def plist(path: Path) -> dict:
    try:
        with path.open("rb") as handle:
            value = plistlib.load(handle)
    except (OSError, plistlib.InvalidFileException) as exc:
        fail(f"cannot parse {path}: {exc}")
    if not isinstance(value, dict):
        fail(f"{path}: expected plist dictionary")
    return value


def require(owner: Path, body: str, needle: str) -> None:
    if needle not in body:
        fail(f"{owner}: missing {needle!r}")


def verify_entitlements(root: Path) -> None:
    path = root / "ios/MosaicFileProvider/MosaicFileProvider.entitlements"
    data = plist(path)
    if data.get("application-identifier") != f"TEAMID0000.{PROVIDER_BUNDLE}":
        fail(f"{path}: wrong application-identifier")
    groups = data.get("com.apple.security.application-groups", [])
    if groups != [VFS_GROUP]:
        fail(f"{path}: File Provider must receive only {VFS_GROUP!r}, got {groups!r}")

    host = plist(root / "apps/mobile-host/config/MosaicMobile.entitlements")
    if VFS_GROUP not in host.get("com.apple.security.application-groups", []):
        fail("mobile host is missing the shared VFS app-group")


def verify_info(root: Path) -> None:
    path = root / "ios/MosaicFileProvider/Sources/Info.plist"
    data = plist(path)
    extension = data.get("NSExtension", {})
    if extension.get("NSExtensionPointIdentifier") != "com.apple.fileprovider-nonui":
        fail(f"{path}: must use the nonreplicated File Provider extension point")
    if extension.get("NSExtensionFileProviderDocumentGroup") != VFS_GROUP:
        fail(f"{path}: document group must be {VFS_GROUP}")
    if extension.get("NSExtensionFileProviderSupportsEnumeration") is not True:
        fail(f"{path}: enumeration support must be declared")
    if extension.get("NSExtensionPrincipalClass") != PROVIDER_PRINCIPAL:
        fail(f"{path}: principal class must be {PROVIDER_PRINCIPAL}")


def verify_xcodegen(root: Path) -> None:
    path = root / "ios/MosaicFileProvider/project.yml"
    body = text(path)
    require(path, body, "MosaicFileProvider:")
    require(path, body, f"PRODUCT_BUNDLE_IDENTIFIER: {PROVIDER_BUNDLE}")
    require(path, body, "CODE_SIGN_ENTITLEMENTS: MosaicFileProvider.entitlements")
    require(path, body, "../../src/platform/ios/MosaicSharedVFSStorage.m")
    require(path, body, "APPLICATION_EXTENSION_API_ONLY: YES")
    require(path, body, "-framework FileProvider")


def verify_shared_storage(root: Path) -> None:
    header = root / "src/platform/ios/MosaicSharedVFSStorage.h"
    impl = root / "src/platform/ios/MosaicSharedVFSStorage.m"
    h = text(header)
    m = text(impl)
    require(header, h, "MOSAICMigrateLegacyVFSIfNeeded")
    require(impl, m, f'@"{VFS_GROUP}"')
    for mount in ("Applications", "Files", "AppData", "Shared"):
        require(impl, m, f'@"{mount}"')
    require(impl, m, '.migration-v1.complete')
    if "removeItemAtURL:source" in m or "removeItemAtPath:source" in m:
        fail(f"{impl}: bootstrap migration must remain non-destructive")

    library = root / "apps/mobile-host/library/MosaicLibrary.mm"
    library_body = text(library)
    require(library, library_body, "MOSAICMigrateLegacyVFSIfNeeded")
    require(library, library_body, "MOSAICSharedVFSApplicationsURL")
    require(library, library_body, "MOSAICSharedVFSAppDataURL")

    vfs = root / "apps/mobile-host/storage/vfs/MosaicVirtualFileSystem.mm"
    vfs_body = text(vfs)
    require(vfs, vfs_body, "MOSAICSharedVFSRootURL")
    require(vfs, vfs_body, "MOSAICSharedVFSFilesURL")
    require(vfs, vfs_body, "MOSAICSharedVFSSharedURL")

    cmake = root / "apps/mobile-host/CMakeLists.txt"
    require(cmake, text(cmake), "../../src/platform/ios/MosaicSharedVFSStorage.m")


def verify_provider_boundaries(root: Path) -> None:
    path = root / "ios/MosaicFileProvider/Sources/MosaicFileProviderExtension.m"
    body = text(path)
    for fragment in (
        "MOSAICSharedVFSRootURL",
        "MosaicFilesystemIdentity",
        "id.",
        "scanForFilesystemIdentity",
        "NSDirectoryEnumerationSkipsHiddenFiles",
        "NSURLIsSymbolicLinkKey",
        "MosaicRelativeIsApplications",
        "relativePathIsWritable",
        "NSFileProviderItemCapabilitiesAllowsReading",
        "NSFileProviderItemCapabilitiesAllowsAddingSubItems",
        "startProvidingItemAtURL",
        "stopProvidingItemAtURL",
        "createDirectoryWithName",
        "deleteItemWithIdentifier",
        "importDocumentAtURL",
        "renameItemWithIdentifier",
        "reparentItemWithIdentifier",
    ):
        require(path, body, fragment)
    if "NSDocumentDirectory" in body or "NSHomeDirectory" in body:
        fail(f"{path}: provider must not discover the host/private iOS filesystem")
    if "AllowsAll" in body:
        fail(f"{path}: blanket File Provider capabilities are forbidden")

    placeholder = root / "ios/MosaicFileProvider/Sources/MosaicFileProviderSafeExtension.m"
    placeholder_body = text(placeholder)
    require(placeholder, placeholder_body, "MosaicFileProviderSafeExtension")
    require(placeholder, placeholder_body, "placeholderURLForURL:url")
    require(placeholder, placeholder_body, "writePlaceholderAtURL:placeholderURL")
    require(placeholder, placeholder_body, "withMetadata:item")
    if "withMetadata:[self placeholderMetadataForItem" in placeholder_body:
        fail(f"{placeholder}: hand-built placeholder metadata is forbidden for the principal implementation")


def verify_packaging(root: Path) -> None:
    path = root / "scripts/build_mobile_host.sh"
    body = text(path)
    for fragment in (
        "MOSAIC_SKIP_FILE_PROVIDER_BUILD",
        "MosaicFileProvider.xcodeproj",
        "MosaicFileProvider.appex",
        "MosaicFileProvider.entitlements",
        f'FILE_PROVIDER_BUNDLE_ID="{PROVIDER_BUNDLE}"',
        f'VFS_GROUP="{VFS_GROUP}"',
        'require_profile_group "$FILE_PROVIDER_PROFILE" "$VFS_GROUP"',
        'require_profile_group "$HOST_PROFILE" "$VFS_GROUP"',
    ):
        require(path, body, fragment)


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify Mosaic Drive File Provider contracts.")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    root = args.root.resolve()
    checks = (
        verify_entitlements,
        verify_info,
        verify_xcodegen,
        verify_shared_storage,
        verify_provider_boundaries,
        verify_packaging,
    )
    try:
        for check in checks:
            check(root)
    except RuntimeError as exc:
        print(f"file-provider contract: FAIL: {exc}", file=sys.stderr)
        return 1
    print("file-provider contract: OK — isolated VFS group, stable IDs, Apple placeholder contract, read-only Applications, packaged appex")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())