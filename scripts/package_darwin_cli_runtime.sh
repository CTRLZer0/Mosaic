#!/bin/bash
# Mosaic — generic Darwin ARM64 CLI package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Wraps a macOS arm64 tool tree with Mosaic's generic iOS provider.
# Changelog:
# - 2026-08-30: convert packaged command executables into loadable iOS dylibs.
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

# GenericDarwinCLIProvider invokes command entry points with dlopen. iOS cannot
# dlopen an MH_EXECUTE image, and it cannot load newly generated code from the
# writable package store. Convert commands before the archive is embedded so
# the app-bundle copy can be signed as trusted, loadable code.
command -v cmake >/dev/null
HOST_BUILD="${MOSAIC_HOST_TOOLS_BUILD_DIR:-$ROOT/.build/host-tools-package}"
cmake -S "$ROOT" -B "$HOST_BUILD" \
  -DMOSAIC_BUILD_HOST_TOOLS=ON \
  -DMOSAIC_BUILD_TESTS=OFF \
  -DMOSAIC_BUILD_EXAMPLES=OFF \
  -DMOSAIC_BUILD_DBT=OFF \
  >/dev/null
cmake --build "$HOST_BUILD" --target mosaic_macho_patch --parallel >/dev/null
PATCHER="$HOST_BUILD/tools/mosaic-macho-patch/mosaic-macho-patch"
[[ -x "$PATCHER" ]] || { echo "mosaic-macho-patch build did not produce $PATCHER" >&2; exit 1; }

while IFS= read -r -d '' command_image; do
  if file -b "$command_image" | grep -q 'Mach-O.*executable.*arm64'; then
    patched_image="$command_image.mosaic-dylib"
    "$PATCHER" "$command_image" "$(basename "$command_image").dylib" "$patched_image"
    chmod 0755 "$patched_image"
    mv "$patched_image" "$command_image"
  fi
done < <(find "$PACKAGE/bin" -type f -print0)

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
  -DMOSAIC_GENERIC_SYNCHRONOUS_TOOLS="${MOSAIC_PACKAGE_SYNCHRONOUS_TOOLS:-0}" \
  -Wl,-install_name,@rpath/GenericDarwinCLIProvider.dylib \
  -o "$PACKAGE/lib/GenericDarwinCLIProvider.dylib"

PROVIDER="$PACKAGE/lib/GenericDarwinCLIProvider.dylib"
if ! nm -gU "$PROVIDER" | grep -q '[[:space:]]_mosaic_runtime_provider_v1$'; then
  echo "GenericDarwinCLIProvider is missing exported mosaic_runtime_provider_v1" >&2
  exit 1
fi

mkdir -p "$OUT"
ZIP="$OUT/$OUTPUT_NAME"
rm -f "$ZIP"
(
  cd "$PACKAGE"
  /usr/bin/zip -qr "$ZIP" .
)
printf '%s\n' "$ZIP"
