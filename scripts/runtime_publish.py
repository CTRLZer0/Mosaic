#!/usr/bin/env python3
# Mosaic — runtime/toolchain package publisher.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Generates deterministic package manifests/catalog entries from ZIP artifacts.
# Changelog:
# - 2026-08-29: publish display name/summary for data-driven product UI.
# - 2026-08-29: publish audience metadata for profile-aware onboarding.
# - 2026-08-29: allow '+' in command tokens such as clang++.
# - 2026-08-29: publish categories, dependencies, bootstrap and auto-update policy.
# - 2026-08-29: initial publishing workflow.

from __future__ import annotations

import argparse
import hashlib
from pathlib import Path
import sys

KINDS = {"node", "python", "bun", "curl", "clang", "rustup", "tool", "custom"}
CATEGORIES = {"runtime", "compiler", "toolchain", "package-manager", "utility", "sdk"}
AUDIENCES = {"all", "developer", "end-user"}
CHANNELS = {"stable", "lts", "preview"}


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def safe_token(value: str, label: str) -> str:
    if not value or any(not (c.isalnum() or c in "._-+") for c in value):
        raise ValueError(f"invalid {label}: {value!r}")
    return value


def display_text(value: str, label: str, limit: int) -> str:
    if len(value.encode("utf-8")) > limit or any(c in value for c in "\0\r\n"):
        raise ValueError(f"invalid {label}")
    return value


def token_list(value: str, label: str) -> list[str]:
    return [safe_token(item.strip(), label) for item in value.split(",") if item.strip()]


def runtime_manifest(args: argparse.Namespace) -> str:
    artifact = args.artifact.resolve()
    if not artifact.is_file():
        raise ValueError(f"artifact does not exist: {artifact}")
    if not args.url.startswith("https://"):
        raise ValueError("artifact URL must use https://")
    if args.entry.startswith("/") or ".." in Path(args.entry).parts:
        raise ValueError("entry must be package-relative and may not contain '..'")

    package_id = safe_token(args.package_id, "package id")
    version = safe_token(args.version, "version")
    commands = token_list(args.commands, "command")
    dependencies = token_list(args.depends, "dependency")
    name = display_text(args.name, "display name", 128)
    summary = display_text(args.summary, "summary", 512)
    if not commands:
        raise ValueError("at least one command is required")
    if package_id in dependencies:
        raise ValueError("package cannot depend on itself")

    lines = ["schema=1", f"id={package_id}"]
    if name:
        lines.append(f"name={name}")
    if summary:
        lines.append(f"summary={summary}")
    lines.extend([
        f"kind={args.kind}",
        f"category={args.category}",
        f"audience={args.audience}",
        f"channel={args.channel}",
        f"version={version}",
        "provider_abi=1",
        f"minimum_mosaic_abi={args.minimum_mosaic_abi}",
        f"bootstrap={'true' if args.bootstrap else 'false'}",
        f"auto_update={'true' if args.auto_update else 'false'}",
        f"depends={','.join(dependencies)}",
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
    return "\n".join(lines)


def add_catalog_entry(catalog: Path, manifest_url: str) -> None:
    if not manifest_url.startswith("https://"):
        raise ValueError("manifest URL must use https://")
    existing = catalog.read_text(encoding="utf-8").splitlines() if catalog.exists() else []
    entries = {line.removeprefix("manifest=") for line in existing if line.startswith("manifest=")}
    entries.add(manifest_url)
    content = ["catalog_schema=1"] + [f"manifest={url}" for url in sorted(entries)] + [""]
    catalog.parent.mkdir(parents=True, exist_ok=True)
    catalog.write_text("\n".join(content), encoding="utf-8")


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Generate a Mosaic package manifest from a ZIP artifact.")
    parser.add_argument("--artifact", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--package-id", required=True)
    parser.add_argument("--name", default="", help="human-readable package name")
    parser.add_argument("--summary", default="", help="short product-facing package description")
    parser.add_argument("--kind", required=True, choices=sorted(KINDS))
    parser.add_argument("--category", default="runtime", choices=sorted(CATEGORIES))
    parser.add_argument("--audience", default="all", choices=sorted(AUDIENCES),
                        help="onboarding recommendation audience; never restricts manual install")
    parser.add_argument("--channel", default="stable", choices=sorted(CHANNELS))
    parser.add_argument("--version", required=True)
    parser.add_argument("--commands", required=True, help="comma-separated commands/aliases")
    parser.add_argument("--depends", default="", help="comma-separated Mosaic package IDs")
    parser.add_argument("--bootstrap", action="store_true", help="automatic infrastructure package")
    parser.add_argument("--auto-update", action="store_true", help="update automatically at app startup")
    parser.add_argument("--url", required=True, help="HTTPS URL where the ZIP will be published")
    parser.add_argument("--entry", required=True, help="provider dylib path inside the ZIP")
    parser.add_argument("--symbol", default="mosaic_runtime_provider_v1")
    parser.add_argument("--platform", default="ios")
    parser.add_argument("--arch", default="arm64")
    parser.add_argument("--minimum-mosaic-abi", type=int, default=1)
    parser.add_argument("--catalog", type=Path)
    parser.add_argument("--manifest-url", help="HTTPS URL for this manifest, required with --catalog")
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
