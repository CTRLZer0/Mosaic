#!/bin/bash
# Mosaic — signed-app runtime bootstrap bundle builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Builds curl + POSIX tools + POSIX shell archives and deterministic
#         manifests for installation without a network catalog.
# Changelog:
# - 2026-08-29: invoke repository builders explicitly through bash; executable
#               file mode is not part of the package-builder contract.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${MOSAIC_BOOTSTRAP_RUNTIME_OUTPUT:-$ROOT/.build/bootstrap-runtimes}"
PACKAGE_OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
BASE_URL="https://github.com/CTRLZer0/Mosaic-Packages/releases/download/runtime-catalog"
mkdir -p "$PACKAGE_OUT"
rm -rf "$OUT"
mkdir -p "$OUT"

TMP="$(mktemp -d "${TMPDIR:-/tmp}/mosaic-bootstrap.XXXXXX")"
trap 'rm -rf "$TMP"' EXIT

capture_value() {
  local file="$1" key="$2"
  sed -n "s/^${key}=//p" "$file" | tail -n 1
}

MOSAIC_RUNTIME_OUTPUT="$PACKAGE_OUT" \
  bash "$ROOT/scripts/build_curl_runtime_ios.sh" | tee "$TMP/curl.env"
MOSAIC_RUNTIME_OUTPUT="$PACKAGE_OUT" \
  bash "$ROOT/scripts/build_posix_tools_runtime_mosaic.sh" | tee "$TMP/posix-tools.env"
MOSAIC_RUNTIME_OUTPUT="$PACKAGE_OUT" \
  bash "$ROOT/scripts/build_posix_shell_runtime_ios.sh" | tee "$TMP/posix-shell.env"

CURL_PACKAGE="$(capture_value "$TMP/curl.env" MOSAIC_CURL_PACKAGE)"
CURL_VERSION="$(capture_value "$TMP/curl.env" MOSAIC_CURL_VERSION)"
POSIX_TOOLS_PACKAGE="$(capture_value "$TMP/posix-tools.env" MOSAIC_POSIX_TOOLS_PACKAGE)"
POSIX_TOOLS_VERSION="$(capture_value "$TMP/posix-tools.env" MOSAIC_POSIX_TOOLS_VERSION)"
POSIX_SHELL_PACKAGE="$(capture_value "$TMP/posix-shell.env" MOSAIC_POSIX_SHELL_PACKAGE)"
POSIX_SHELL_VERSION="$(capture_value "$TMP/posix-shell.env" MOSAIC_POSIX_SHELL_VERSION)"

for value in CURL_PACKAGE CURL_VERSION POSIX_TOOLS_PACKAGE POSIX_TOOLS_VERSION \
             POSIX_SHELL_PACKAGE POSIX_SHELL_VERSION; do
  [[ -n "${!value}" ]] || { echo "missing builder output: $value" >&2; exit 1; }
done
for archive in "$CURL_PACKAGE" "$POSIX_TOOLS_PACKAGE" "$POSIX_SHELL_PACKAGE"; do
  [[ -f "$archive" ]] || { echo "bootstrap archive missing: $archive" >&2; exit 1; }
done

cp "$CURL_PACKAGE" "$OUT/curl.zip"
cp "$POSIX_TOOLS_PACKAGE" "$OUT/posix-tools.zip"
cp "$POSIX_SHELL_PACKAGE" "$OUT/posix-shell.zip"

POSIX_TOOLS_COMMANDS="$(python3 - "$OUT/posix-tools.zip" <<'PY'
import re, sys, zipfile
safe = re.compile(r'^[A-Za-z0-9._+\-]+$')
with zipfile.ZipFile(sys.argv[1]) as archive:
    commands = sorted({
        item.filename[4:]
        for item in archive.infolist()
        if item.filename.startswith('bin/')
        and '/' not in item.filename[4:].rstrip('/')
        and item.filename[4:]
        and safe.fullmatch(item.filename[4:])
    })
print(','.join(commands))
PY
)"
[[ -n "$POSIX_TOOLS_COMMANDS" ]] || { echo "POSIX tools package exposes no commands" >&2; exit 1; }

python3 "$ROOT/scripts/runtime_publish.py" \
  --artifact "$OUT/curl.zip" \
  --output "$OUT/curl.manifest" \
  --package-id org.mosaic.runtime.curl \
  --name curl \
  --summary "Network transfer utility used by Mosaic and command-line workflows." \
  --kind curl \
  --category utility \
  --audience all \
  --channel stable \
  --version "$CURL_VERSION" \
  --commands curl \
  --bootstrap \
  --auto-update \
  --url "$BASE_URL/$(basename "$CURL_PACKAGE")" \
  --entry lib/CurlProvider.dylib

python3 "$ROOT/scripts/runtime_publish.py" \
  --artifact "$OUT/posix-tools.zip" \
  --output "$OUT/posix-tools.manifest" \
  --package-id org.mosaic.runtime.posix-tools \
  --name "POSIX Tools" \
  --summary "Portable awk, find, sed, checksums and common command-line utilities for scripts and installers." \
  --kind tool \
  --category utility \
  --audience all \
  --channel stable \
  --version "$POSIX_TOOLS_VERSION" \
  --commands "$POSIX_TOOLS_COMMANDS" \
  --bootstrap \
  --auto-update \
  --url "$BASE_URL/$(basename "$POSIX_TOOLS_PACKAGE")" \
  --entry lib/GenericDarwinCLIProvider.dylib

python3 "$ROOT/scripts/runtime_publish.py" \
  --artifact "$OUT/posix-shell.zip" \
  --output "$OUT/posix-shell.manifest" \
  --package-id org.mosaic.runtime.posix-shell \
  --name "POSIX Shell" \
  --summary "Full POSIX shell engine used by installers, scripts and command-line workflows." \
  --kind custom \
  --category runtime \
  --audience all \
  --channel stable \
  --version "$POSIX_SHELL_VERSION" \
  --commands mosaic-posix-sh \
  --depends org.mosaic.runtime.posix-tools \
  --bootstrap \
  --auto-update \
  --url "$BASE_URL/$(basename "$POSIX_SHELL_PACKAGE")" \
  --entry lib/PosixShellProvider.dylib \
  --minimum-mosaic-abi 2

for name in curl posix-tools posix-shell; do
  [[ -s "$OUT/$name.zip" ]] || { echo "$name.zip missing" >&2; exit 1; }
  [[ -s "$OUT/$name.manifest" ]] || { echo "$name.manifest missing" >&2; exit 1; }
done

printf 'MOSAIC_BOOTSTRAP_RUNTIME_DIR=%s\n' "$OUT"
printf 'MOSAIC_BOOTSTRAP_CURL_VERSION=%s\n' "$CURL_VERSION"
printf 'MOSAIC_BOOTSTRAP_POSIX_TOOLS_VERSION=%s\n' "$POSIX_TOOLS_VERSION"
printf 'MOSAIC_BOOTSTRAP_POSIX_SHELL_VERSION=%s\n' "$POSIX_SHELL_VERSION"
