#!/bin/bash
# Mosaic — Bun runtime package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Packages official Bun Darwin ARM64 as a Mosaic-transformed payload with an iOS provider.
# Changelog: 2026-08-29 — initial reproducible builder.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${MOSAIC_BUN_VERSION:-1.4.0}"
WORK="${MOSAIC_RUNTIME_WORK:-$ROOT/.build/runtime-bun}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
DEPLOYMENT_TARGET="${MOSAIC_IOS_DEPLOYMENT_TARGET:-17.4}"
ARCHIVE_URL="${MOSAIC_BUN_ARCHIVE_URL:-https://github.com/oven-sh/bun/releases/download/bun-v$VERSION/bun-darwin-aarch64.zip}"

command -v xcrun >/dev/null
command -v unzip >/dev/null
command -v zip >/dev/null
command -v curl >/dev/null

rm -rf "$WORK"
mkdir -p "$WORK/download" "$WORK/package/lib" "$WORK/package/Runtime" "$OUT"
ARCHIVE="$WORK/download/bun.zip"
curl --fail --location --retry 3 --output "$ARCHIVE" "$ARCHIVE_URL"
unzip -q "$ARCHIVE" -d "$WORK/download/extracted"
BUN="$(find "$WORK/download/extracted" -type f -name bun -print -quit)"
if [[ -z "$BUN" ]]; then
  echo "official Bun archive does not contain bun" >&2
  exit 1
fi

# iOS package installation later converts this official Darwin ARM64 MH_EXECUTE
# to a loadable image using MosaicMachO and signs it for the selected runner.
cp "$BUN" "$WORK/package/Runtime/bun"
chmod 0755 "$WORK/package/Runtime/bun"

SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
CXX="$(xcrun --sdk iphoneos --find clang++)"
"$CXX" \
  -std=c++20 -O3 -DNDEBUG -fvisibility=hidden \
  -arch arm64 -isysroot "$SDK" -miphoneos-version-min="$DEPLOYMENT_TARGET" \
  -I"$ROOT/src/runtime/include" \
  -I"$ROOT/src/runtime/providers/common" \
  -dynamiclib "$ROOT/src/runtime/providers/bun/BunProvider.cpp" \
  -Wl,-install_name,@rpath/BunProvider.dylib \
  -DMOSAIC_BUN_RUNTIME_VERSION=\"$VERSION\" \
  -o "$WORK/package/lib/BunProvider.dylib"

ZIP="$OUT/bun-$VERSION-ios-arm64.zip"
rm -f "$ZIP"
(
  cd "$WORK/package"
  /usr/bin/zip -qry "$ZIP" .
)

echo "Bun runtime package: $ZIP"
echo "Version: $VERSION"
echo "Entry: lib/BunProvider.dylib"
echo "Commands: bun,bunx"
