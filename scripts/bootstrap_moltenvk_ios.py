#!/usr/bin/env python3
"""Stage the checksum-pinned official iOS MoltenVK release for mobile builds."""
import hashlib
import pathlib
import shutil
import tarfile
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parents[1]
VERSION = "1.4.2"
DIGEST = "b5d947b1660e6e9fed40b9cd2387e160aaab9e80b775c0cef7e14059405178c1"


def main():
    work = ROOT / ".build" / f"moltenvk-{VERSION}"
    work.mkdir(parents=True, exist_ok=True)
    archive = work / "MoltenVK-ios.tar"
    if not archive.exists():
        temporary = archive.with_suffix(".download")
        urllib.request.urlretrieve(
            f"https://github.com/KhronosGroup/MoltenVK/releases/download/v{VERSION}/MoltenVK-ios.tar",
            temporary)
        if hashlib.sha256(temporary.read_bytes()).hexdigest() != DIGEST:
            raise RuntimeError("MoltenVK archive checksum mismatch")
        temporary.replace(archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != DIGEST:
        raise RuntimeError("MoltenVK archive checksum mismatch")
    with tarfile.open(archive) as source:
        source.extractall(work, filter="data")
    framework = work / "MoltenVK/MoltenVK/dynamic/MoltenVK.xcframework/ios-arm64/MoltenVK.framework"
    destination = ROOT / "third_party/staged/MoltenVK.framework"
    if destination.exists():
        shutil.rmtree(destination)
    shutil.copytree(framework, destination, symlinks=True)
    # Keep the official package's notices alongside the staged provider.
    for notice in (work / "MoltenVK").glob("*LICENSE*"):
        if notice.is_file():
            shutil.copy2(notice, destination / notice.name)
    print(destination)


if __name__ == "__main__":
    main()
