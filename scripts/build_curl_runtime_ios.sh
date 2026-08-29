#!/bin/bash
# Mosaic — curl iOS runtime/tool package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Builds upstream curltool+libcurl for iOS and links the full Mosaic CLI provider.
# Changelog: 2026-08-29 — initial reproducible builder.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${MOSAIC_CURL_VERSION:-8.21.0}"
SOURCE_REF="${MOSAIC_CURL_SOURCE_REF:-curl-${VERSION//./_}}"
SOURCE_REPO="${MOSAIC_CURL_SOURCE_REPO:-https://github.com/curl/curl.git}"
WORK="${MOSAIC_RUNTIME_WORK:-$ROOT/.build/runtime-curl}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
DEPLOYMENT_TARGET="${MOSAIC_IOS_DEPLOYMENT_TARGET:-17.4}"

command -v git >/dev/null
command -v cmake >/dev/null
command -v xcrun >/dev/null
command -v zip >/dev/null

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"
git clone --filter=blob:none --branch "$SOURCE_REF" --depth=1 "$SOURCE_REPO" "$WORK/curl"

cat > "$WORK/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.28)
project(MosaicCurlRuntime LANGUAGES C CXX)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
set(BUILD_CURL_EXE ON CACHE BOOL "" FORCE)
set(CURL_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CURL_USE_SECTRANSP ON CACHE BOOL "" FORCE)
set(CURL_USE_LIBPSL OFF CACHE BOOL "" FORCE)
set(CURL_USE_LIBSSH2 OFF CACHE BOOL "" FORCE)
set(CURL_ZLIB OFF CACHE STRING "" FORCE)
set(CURL_BROTLI OFF CACHE STRING "" FORCE)
set(CURL_ZSTD OFF CACHE STRING "" FORCE)
set(CURL_LDAP OFF CACHE BOOL "" FORCE)
set(CURL_DISABLE_LDAP ON CACHE BOOL "" FORCE)
set(CURL_DISABLE_LDAPS ON CACHE BOOL "" FORCE)
add_subdirectory("$WORK/curl" curl-build)
add_library(MosaicCurlProvider SHARED
  "$ROOT/src/runtime/providers/curl/CurlProvider.cpp"
  "$ROOT/src/runtime/providers/curl/CurlToolEntry.c")
target_compile_features(MosaicCurlProvider PRIVATE cxx_std_20)
target_compile_options(MosaicCurlProvider PRIVATE -O3 -fvisibility=hidden)
target_compile_definitions(MosaicCurlProvider PRIVATE MOSAIC_CURL_RUNTIME_VERSION=\"$VERSION\")
target_include_directories(MosaicCurlProvider PRIVATE
  "$ROOT/src/runtime/include"
  "$ROOT/src/runtime/providers/common"
  "$WORK/curl/src"
  "\${CMAKE_CURRENT_BINARY_DIR}/curl-build/src"
  "$WORK/curl/lib"
  "\${CMAKE_CURRENT_BINARY_DIR}/curl-build/lib")
target_link_libraries(MosaicCurlProvider PRIVATE curltool libcurl)
set_target_properties(MosaicCurlProvider PROPERTIES
  PREFIX ""
  OUTPUT_NAME "CurlProvider"
  BUILD_WITH_INSTALL_RPATH ON
  INSTALL_RPATH "@loader_path/../Frameworks")
EOF

cmake -S "$WORK" -B "$WORK/build" -G Xcode \
  -DCMAKE_SYSTEM_NAME=iOS \
  -DCMAKE_OSX_SYSROOT=iphoneos \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_DEPLOYMENT_TARGET="$DEPLOYMENT_TARGET" \
  -DCMAKE_XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED=NO \
  -DCMAKE_BUILD_TYPE=Release
cmake --build "$WORK/build" --config Release --target MosaicCurlProvider -- -quiet

PROVIDER="$(find "$WORK/build" -name CurlProvider.dylib -type f -print -quit)"
if [[ -z "$PROVIDER" ]]; then
  echo "CurlProvider.dylib not found" >&2
  exit 1
fi

PACKAGE="$WORK/package"
mkdir -p "$PACKAGE/lib"
cp "$PROVIDER" "$PACKAGE/lib/CurlProvider.dylib"

ZIP="$OUT/curl-$VERSION-ios-arm64.zip"
rm -f "$ZIP"
(
  cd "$PACKAGE"
  /usr/bin/zip -qry "$ZIP" .
)

echo "curl runtime package: $ZIP"
echo "Version: $VERSION"
echo "Entry: lib/CurlProvider.dylib"
echo "Commands: curl"
