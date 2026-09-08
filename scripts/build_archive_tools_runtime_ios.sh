#!/bin/bash
# Mosaic — archive-tools iOS runtime package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Cross-builds libarchive for iOS arm64 and packages tar/unzip/gzip tools.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${MOSAIC_LIBARCHIVE_VERSION:-3.8.1}"
SOURCE_REF="${MOSAIC_LIBARCHIVE_SOURCE_REF:-v$VERSION}"
SOURCE_REPO="${MOSAIC_LIBARCHIVE_SOURCE_REPO:-https://github.com/libarchive/libarchive.git}"
WORK="${MOSAIC_RUNTIME_WORK:-$ROOT/.build/runtime-archive-tools}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
DEPLOYMENT_TARGET="${MOSAIC_IOS_DEPLOYMENT_TARGET:-17.4}"

command -v git >/dev/null
command -v cmake >/dev/null
command -v xcrun >/dev/null
command -v zip >/dev/null

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"
git clone --filter=blob:none --branch "$SOURCE_REF" --depth=1 "$SOURCE_REPO" "$WORK/libarchive"

SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
CC="$(xcrun --sdk iphoneos --find clang)"
CXX="$(xcrun --sdk iphoneos --find clang++)"

cmake -S "$WORK/libarchive" -B "$WORK/build" \
  -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_OSX_SYSROOT="$SDK" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$DEPLOYMENT_TARGET" \
  -DCMAKE_C_COMPILER="$CC" \
  -DCMAKE_CXX_COMPILER="$CXX" \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_SHARED_LIBS=OFF \
  -DENABLE_TEST=OFF \
  -DENABLE_INSTALL=OFF \
  -DENABLE_OPENSSL=OFF \
  -DENABLE_MBEDTLS=OFF \
  -DENABLE_NETTLE=OFF \
  -DENABLE_LZMA=OFF \
  -DENABLE_ZSTD=OFF \
  -DENABLE_BZip2=OFF \
  -DENABLE_LIBXML2=OFF \
  -DENABLE_EXPAT=OFF \
  -DENABLE_PCREPOSIX=OFF
cmake --build "$WORK/build" --config Release --target archive_static --parallel

ARCHIVE_LIB="$(find "$WORK/build" -name 'libarchive.a' -type f -print -quit)"
if [[ -z "$ARCHIVE_LIB" ]]; then
  echo "libarchive.a not found" >&2
  exit 1
fi

PACKAGE="$WORK/package"
mkdir -p "$PACKAGE/lib"
"$CXX" \
  -std=c++20 -O3 -DNDEBUG -fvisibility=hidden \
  -arch arm64 -isysroot "$SDK" -miphoneos-version-min="$DEPLOYMENT_TARGET" \
  -I"$ROOT/src/runtime/include" \
  -I"$ROOT/src/runtime/providers/common" \
  -I"$WORK/libarchive/libarchive" \
  -I"$WORK/build" \
  -dynamiclib "$ROOT/src/runtime/providers/archive-tools/ArchiveToolsProvider.cpp" \
  "$ARCHIVE_LIB" -lz -liconv \
  -Wl,-install_name,@rpath/ArchiveToolsProvider.dylib \
  -DMOSAIC_ARCHIVE_TOOLS_VERSION=\"$VERSION\" \
  -o "$PACKAGE/lib/ArchiveToolsProvider.dylib"

ZIP="$OUT/archive-tools-$VERSION-ios-arm64.zip"
rm -f "$ZIP"
(
  cd "$PACKAGE"
  /usr/bin/zip -qry "$ZIP" .
)

echo "Archive tools runtime package: $ZIP"
echo "Version: $VERSION"
echo "Entry: lib/ArchiveToolsProvider.dylib"
echo "Commands: tar,unzip,gzip,gunzip"
# Machine-readable output consumed by runtime-catalog publishing workflows.
echo "MOSAIC_ARCHIVE_TOOLS_PACKAGE=$ZIP"
echo "MOSAIC_ARCHIVE_TOOLS_VERSION=$VERSION"
