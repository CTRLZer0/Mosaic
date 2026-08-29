#!/bin/bash
# Mosaic — generic Darwin ARM64 CLI package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Wraps a macOS arm64 tool tree with Mosaic's generic iOS provider.
# Changelog:
# - 2026-08-29: dereference command symlinks for deterministic ZIP extraction/signing.
# - 2026-08-29: initial builder.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
: "${MOSAIC_PACKAGE_ID:?set MOSAIC_PACKAGE_ID}"
: "${MOSAIC_PACKAGE_VERSION:?set MOSAIC_PACKAGE_VERSION}"
: "${MOSAIC_PACKAGE_TREE:?set MOSAIC_PACKAGE_TREE to a tree containing bin/}"

TREE="$(cd "$MOSAIC_PACKAGE_TREE" && pwd)"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
DEPLOYMENT_TARGET="${MOSAIC_IOS_DEPLOYMENT_TARGET:-17.4}"
OUTPUT_NAME="${MOSAIC_PACKAGE_OUTPUT_NAME:-${MOSAIC_PACKAGE_ID}-${MOSAIC_PACKAGE_VERSION}-ios-arm64.zip}"

[[ -d "$TREE/bin" ]] || { echo "package tree must contain bin/" >&2; exit 1; }
command -v xcrun >/dev/null
command -v zip >/dev/null

WORK="$(mktemp -d "${TMPDIR:-/tmp}/mosaic-tool.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
PACKAGE="$WORK/package"
mkdir -p "$PACKAGE/lib"
# ZIP symlink semantics differ across extractors. Materialize linked commands
# now so every catalog command is a regular Mach-O that Mosaic can patch/sign.
cp -RL "$TREE"/. "$PACKAGE"/

SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
CXX="$(xcrun --sdk iphoneos --find clang++)"
"$CXX" \
  -std=c++20 -O3 -DNDEBUG -fvisibility=hidden \
  -arch arm64 -isysroot "$SDK" -miphoneos-version-min="$DEPLOYMENT_TARGET" \
  -I"$ROOT/src/runtime/include" \
  -I"$ROOT/src/runtime/providers/common" \
  -dynamiclib "$ROOT/src/runtime/providers/generic-darwin/GenericDarwinCLIProvider.cpp" \
  -DMOSAIC_GENERIC_PACKAGE_ID=\"$MOSAIC_PACKAGE_ID\" \
  -DMOSAIC_GENERIC_PACKAGE_VERSION=\"$MOSAIC_PACKAGE_VERSION\" \
  -Wl,-install_name,@rpath/GenericDarwinCLIProvider.dylib \
  -o "$PACKAGE/lib/GenericDarwinCLIProvider.dylib"

mkdir -p "$OUT"
ZIP="$OUT/$OUTPUT_NAME"
rm -f "$ZIP"
(
  cd "$PACKAGE"
  /usr/bin/zip -qr "$ZIP" .
)
printf '%s\n' "$ZIP"
