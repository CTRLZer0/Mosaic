#!/usr/bin/env python3
"""Stage verified bootstrap runtime packages in a Mosaic application bundle."""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path, PurePosixPath
import shutil
import stat
import tempfile
import urllib.parse
import urllib.request
import zipfile


DEFAULT_CATALOG_URL = (
    "https://github.com/CTRLZer0/Mosaic-Packages/"
    "releases/download/runtime-catalog/catalog.txt"
)
DEFAULT_PACKAGE_IDS = (
    "org.mosaic.runtime.curl",
    "org.mosaic.runtime.posix-tools",
    "org.mosaic.runtime.posix-shell",
)
MAX_CATALOG_BYTES = 256 * 1024
MAX_MANIFEST_BYTES = 64 * 1024
MAX_ARTIFACT_BYTES = 256 * 1024 * 1024


class StagingError(RuntimeError):
    pass


def download(url: str, limit: int) -> bytes:
    parsed = urllib.parse.urlparse(url)
    if parsed.scheme != "https" or not parsed.netloc:
        raise StagingError(f"URL HTTPS non valido: {url}")
    request = urllib.request.Request(url, headers={"User-Agent": "Mosaic-runtime-packager/1"})
    with urllib.request.urlopen(request, timeout=60) as response:
        declared = response.headers.get("Content-Length")
        if declared is not None and int(declared) > limit:
            raise StagingError(f"download oltre il limite configurato: {url}")
        data = response.read(limit + 1)
    if len(data) > limit:
        raise StagingError(f"download oltre il limite configurato: {url}")
    return data


def parse_assignments(text: str) -> dict[str, str]:
    values: dict[str, str] = {}
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or line == "[[artifact]]":
            continue
        if "=" not in line:
            raise StagingError(f"riga metadata non valida: {raw_line}")
        key, value = line.split("=", 1)
        values[key.strip()] = value.strip()
    return values


def catalog_manifests(text: str) -> list[str]:
    schema = None
    manifests: list[str] = []
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("catalog_schema="):
            schema = line.split("=", 1)[1]
        elif line.startswith("manifest="):
            manifests.append(line.split("=", 1)[1])
        else:
            raise StagingError(f"riga catalogo non valida: {raw_line}")
    if schema != "1" or not manifests:
        raise StagingError("catalogo runtime assente o con schema non supportato")
    return manifests


def verified_artifact(manifest: dict[str, str], cache_dir: Path) -> Path:
    url = manifest.get("url", "")
    expected_digest = manifest.get("sha256", "").lower()
    try:
        expected_size = int(manifest.get("size", ""))
    except ValueError as exc:
        raise StagingError("dimensione artifact non valida") from exc
    if len(expected_digest) != 64 or any(c not in "0123456789abcdef" for c in expected_digest):
        raise StagingError("SHA-256 artifact non valido")
    if expected_size <= 0 or expected_size > MAX_ARTIFACT_BYTES:
        raise StagingError("dimensione artifact fuori limite")

    filename = PurePosixPath(urllib.parse.urlparse(url).path).name
    if not filename or filename in {".", ".."}:
        raise StagingError("nome artifact non valido")
    cache_dir.mkdir(parents=True, exist_ok=True)
    cached = cache_dir / f"{expected_digest}-{filename}"

    def valid(path: Path) -> bool:
        if not path.is_file() or path.stat().st_size != expected_size:
            return False
        digest = hashlib.sha256()
        with path.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                digest.update(chunk)
        return digest.hexdigest() == expected_digest

    if valid(cached):
        return cached
    data = download(url, MAX_ARTIFACT_BYTES)
    if len(data) != expected_size or hashlib.sha256(data).hexdigest() != expected_digest:
        raise StagingError(f"integrità artifact non valida: {filename}")
    temporary = cached.with_suffix(cached.suffix + ".tmp")
    temporary.write_bytes(data)
    os.replace(temporary, cached)
    return cached


def safe_extract(archive_path: Path, destination: Path, required_entry: str) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=f".{destination.name}-", dir=destination.parent) as raw:
        staging = Path(raw)
        with zipfile.ZipFile(archive_path) as archive:
            for item in archive.infolist():
                name = PurePosixPath(item.filename)
                if (
                    name.is_absolute()
                    or not name.parts
                    or any(part in {"", ".", ".."} for part in name.parts)
                    or any(any(ord(character) < 32 for character in part) for part in name.parts)
                ):
                    raise StagingError(f"percorso ZIP non sicuro: {item.filename!r}")
                mode = item.external_attr >> 16
                file_type = stat.S_IFMT(mode)
                if file_type == stat.S_IFLNK:
                    raise StagingError(f"symlink ZIP non consentito: {item.filename}")
                if file_type not in {0, stat.S_IFREG, stat.S_IFDIR}:
                    raise StagingError(f"tipo ZIP non consentito: {item.filename}")
                target = staging.joinpath(*name.parts)
                if item.is_dir():
                    target.mkdir(parents=True, exist_ok=True)
                    continue
                target.parent.mkdir(parents=True, exist_ok=True)
                with archive.open(item) as source, target.open("wb") as output:
                    shutil.copyfileobj(source, output)
                permissions = stat.S_IMODE(mode)
                if permissions:
                    target.chmod(permissions)

        entry = staging.joinpath(*PurePosixPath(required_entry).parts)
        if not entry.is_file():
            raise StagingError(f"entry provider assente: {required_entry}")
        if destination.exists():
            shutil.rmtree(destination)
        os.replace(staging, destination)


def stage(args: argparse.Namespace) -> None:
    host_app = args.host_app.resolve()
    if not host_app.is_dir() or host_app.suffix != ".app":
        raise StagingError(f"bundle applicazione non valido: {host_app}")
    package_ids = tuple(args.package_id or DEFAULT_PACKAGE_IDS)
    if len(set(package_ids)) != len(package_ids):
        raise StagingError("package runtime duplicato")

    catalog = download(args.catalog_url, MAX_CATALOG_BYTES).decode("utf-8")
    manifests: dict[str, tuple[dict[str, str], str]] = {}
    for manifest_url in catalog_manifests(catalog):
        manifest_text = download(manifest_url, MAX_MANIFEST_BYTES).decode("utf-8")
        metadata = parse_assignments(manifest_text)
        package_id = metadata.get("id", "")
        if package_id in manifests:
            raise StagingError(f"manifest duplicato per {package_id}")
        manifests[package_id] = (metadata, manifest_text)

    provider_root = host_app / "Mosaic" / "RuntimeProviders"
    provider_root.mkdir(parents=True, exist_ok=True)
    for package_id in package_ids:
        if package_id not in manifests:
            raise StagingError(f"package bootstrap assente dal catalogo: {package_id}")
        manifest, manifest_text = manifests[package_id]
        if manifest.get("bootstrap") != "true":
            raise StagingError(f"package non marcato bootstrap: {package_id}")
        if manifest.get("platform") != "ios" or manifest.get("arch") != "arm64":
            raise StagingError(f"artifact iOS arm64 assente: {package_id}")
        entry = manifest.get("entry", "")
        entry_path = PurePosixPath(entry)
        if entry_path.is_absolute() or any(part in {"", ".", ".."} for part in entry_path.parts):
            raise StagingError(f"entry provider non valida: {package_id}")
        artifact = verified_artifact(manifest, args.cache_dir)
        destination = provider_root / package_id
        safe_extract(artifact, destination, entry)
        (destination / "manifest.txt").write_text(manifest_text, encoding="utf-8")
        print(f"Provider runtime incorporato: {package_id} {manifest.get('version', '')}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host-app", type=Path, required=True)
    parser.add_argument("--catalog-url", default=DEFAULT_CATALOG_URL)
    parser.add_argument("--cache-dir", type=Path, default=Path(".build/runtime-provider-cache"))
    parser.add_argument("--package-id", action="append")
    args = parser.parse_args()
    try:
        stage(args)
    except (OSError, UnicodeError, urllib.error.URLError, zipfile.BadZipFile, StagingError) as exc:
        parser.error(str(exc))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
