#!/usr/bin/env python3
# Mosaic — runtime package publisher.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Generates deterministic runtime manifests/catalog entries from built ZIP artifacts.
# Changelog: 2026-08-29 — initial publishing workflow.

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import sys

KINDS = {"node", "python", "bun", "curl", "custom"}
CHANNELS = {"stable", "lts", "preview"}


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def safe_token(value: str, label: str) -> str:
    if not value or any(not (c.isalnum() or c in "._-") for c in value):
        raise ValueError(f"invalid {label}: {value!r}")
    return value


def runtime_manifest(args: argparse.Namespace) -> str:
    artifact = args.artifact.resolve()
    if not artifact.is_file():
        raise ValueError(f"artifact does not exist: {artifact}")
    if args.kind not in KINDS:
        raise ValueError(f"unsupported kind: {args.kind}")
    if args.channel not in CHANNELS:
        raise ValueError(f"unsupported channel: {args.channel}")
    if not args.url.startswith("https://"):
        raise ValueError("artifact URL must use https://")
    if args.entry.startswith("/") or ".." in Path(args.entry).parts:
        raise ValueError("entry must be package-relative and may not contain '..'")

    package_id = safe_token(args.package_id, "package id")
    version = safe_token(args.version, "version")
    commands = [safe_token(item.strip(), "command") for item in args.commands.split(",") if item.strip()]
    if not commands:
        raise ValueError("at least one command is required")

    return "\n".join([
        "schema=1",
        f"id={package_id}",
        f"kind={args.kind}",
        f"channel={args.channel}",
        f"version={version}",
        "provider_abi=1",
        f"minimum_mosaic_abi={args.minimum_mosaic_abi}",
        f"commands={','.join(commands)}",
        "[[artifact]]",
        f"platform={safe_token(args.platform, 'platform')}",
        f"arch={safe_token(args.arch, 'architecture')}",
        f"url={args.url}",
        f"sha256={sha256(artifact)}",
        f"entry={args.entry}",
        f"symbol={safe_token(args.symbol, 'provider symbol')}",
        f"size={artifact.stat().st_size}",
        "",
    ])


def add_catalog_entry(catalog: Path, manifest_url: str) -> None:
    if not manifest_url.startswith("https://"):
        raise ValueError("manifest URL must use https://")
    existing: list[str] = []
    if catalog.exists():
        existing = catalog.read_text(encoding="utf-8").splitlines()
    entries = {
        line.removeprefix("manifest=")
        for line in existing
        if line.startswith("manifest=")
    }
    entries.add(manifest_url)
    content = ["catalog_schema=1"] + [f"manifest={url}" for url in sorted(entries)] + [""]
    catalog.parent.mkdir(parents=True, exist_ok=True)
    catalog.write_text("\n".join(content), encoding="utf-8")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Generate a Mosaic runtime package manifest from a built ZIP artifact."
    )
    parser.add_argument("--artifact", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--package-id", required=True)
    parser.add_argument("--kind", required=True, choices=sorted(KINDS))
    parser.add_argument("--channel", default="stable", choices=sorted(CHANNELS))
    parser.add_argument("--version", required=True)
    parser.add_argument("--commands", required=True,
                        help="comma-separated command/alias list, e.g. node,nodejs,npm,npx")
    parser.add_argument("--url", required=True, help="HTTPS URL where the ZIP will be published")
    parser.add_argument("--entry", required=True, help="provider dylib path inside the ZIP")
    parser.add_argument("--symbol", default="mosaic_runtime_provider_v1")
    parser.add_argument("--platform", default="ios")
    parser.add_argument("--arch", default="arm64")
    parser.add_argument("--minimum-mosaic-abi", type=int, default=1)
    parser.add_argument("--catalog", type=Path)
    parser.add_argument("--manifest-url",
                        help="HTTPS URL for this generated manifest, required with --catalog")
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    try:
        text = runtime_manifest(args)
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(text, encoding="utf-8")
        if args.catalog is not None:
            if not args.manifest_url:
                raise ValueError("--manifest-url is required when --catalog is used")
            add_catalog_entry(args.catalog, args.manifest_url)
    except (OSError, ValueError) as exc:
        print(f"runtime-publish: error: {exc}", file=sys.stderr)
        return 1
    print(f"runtime-publish: wrote {args.output}")
    if args.catalog is not None:
        print(f"runtime-publish: updated {args.catalog}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
