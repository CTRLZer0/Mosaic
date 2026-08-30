#!/bin/bash
# Mosaic — POSIX shell iOS runtime package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Builds mvdan/sh as an iOS arm64 c-archive and wraps it in RuntimeProviderABI.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${MOSAIC_POSIX_SHELL_VERSION:-3.14.0}"
WORK="${MOSAIC_RUNTIME_WORK:-$ROOT/.build/runtime-posix-shell}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
DEPLOYMENT_TARGET="${MOSAIC_IOS_DEPLOYMENT_TARGET:-17.4}"

command -v go >/dev/null
command -v xcrun >/dev/null
command -v zip >/dev/null

rm -rf "$WORK"
mkdir -p "$WORK/source" "$OUT"
cp "$ROOT/src/runtime/providers/posix-shell/main.go" \
   "$ROOT/src/runtime/providers/posix-shell/go.mod" \
   "$WORK/source/"
(
  cd "$WORK/source"
  go mod tidy
)

SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
CC="$(xcrun --sdk iphoneos --find clang)"
export GOOS=ios
export GOARCH=arm64
export CGO_ENABLED=1
export CC
export CGO_CFLAGS="-arch arm64 -isysroot $SDK -miphoneos-version-min=$DEPLOYMENT_TARGET"
export CGO_LDFLAGS="-arch arm64 -isysroot $SDK -miphoneos-version-min=$DEPLOYMENT_TARGET"

(
  cd "$WORK/source"
  go build -trimpath -buildmode=c-archive -ldflags='-s -w' -o "$WORK/libMosaicPosixShell.a" .
)

CXX="$(xcrun --sdk iphoneos --find clang++)"
PACKAGE="$WORK/package"
mkdir -p "$PACKAGE/lib"
"$CXX" \
  -std=c++20 -O3 -DNDEBUG -fvisibility=hidden \
  -arch arm64 -isysroot "$SDK" -miphoneos-version-min="$DEPLOYMENT_TARGET" \
  -I"$ROOT/src/runtime/include" \
  -I"$ROOT/src/runtime/providers/common" \
  -dynamiclib "$ROOT/src/runtime/providers/posix-shell/PosixShellProvider.cpp" \
  "$WORK/libMosaicPosixShell.a" \
  -framework Foundation -framework Security \
  -Wl,-install_name,@rpath/PosixShellProvider.dylib \
  -DMOSAIC_POSIX_SHELL_VERSION=\"$VERSION\" \
  -o "$PACKAGE/lib/PosixShellProvider.dylib"

ZIP="$OUT/posix-shell-$VERSION-ios-arm64.zip"
rm -f "$ZIP"
(
  cd "$PACKAGE"
  /usr/bin/zip -qry "$ZIP" .
)

echo "POSIX shell runtime package: $ZIP"
echo "Version: $VERSION"
echo "Minimum Mosaic ABI: 2"
echo "Entry: lib/PosixShellProvider.dylib"
echo "Commands: mosaic-posix-sh"
# Machine-readable output consumed by runtime-catalog publishing workflows.
echo "MOSAIC_POSIX_SHELL_PACKAGE=$ZIP"
echo "MOSAIC_POSIX_SHELL_VERSION=$VERSION"
