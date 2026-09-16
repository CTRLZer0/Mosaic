#!/bin/bash
# Mosaic — curl iOS runtime/tool package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Builds latest upstream curltool+libcurl for Mosaic iOS bootstrap.
# Changelog:
# - 2026-08-29: resolve latest curl release automatically when version is unset.
# - 2026-08-29: initial reproducible builder.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SOURCE_REPO="${MOSAIC_CURL_SOURCE_REPO:-https://github.com/curl/curl.git}"
VERSION="${MOSAIC_CURL_VERSION:-8.14.1}"
SOURCE_REF="${MOSAIC_CURL_SOURCE_REF:-}"
WORK="${MOSAIC_RUNTIME_WORK:-$ROOT/.build/runtime-curl}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
DEPLOYMENT_TARGET="${MOSAIC_IOS_DEPLOYMENT_TARGET:-17.4}"

command -v git >/dev/null
command -v cmake >/dev/null
command -v xcrun >/dev/null
command -v zip >/dev/null

if [[ -z "$SOURCE_REF" ]]; then
  if [[ -z "$VERSION" ]]; then
    SOURCE_REF="$(git ls-remote --tags --refs "$SOURCE_REPO" 'refs/tags/curl-*' \
      | awk '{print $2}' | sed 's#refs/tags/##' | sort -V | tail -n 1)"
    [[ -n "$SOURCE_REF" ]] || { echo "unable to resolve latest curl release" >&2; exit 1; }
    VERSION="${SOURCE_REF#curl-}"
    VERSION="${VERSION//_/.}"
  else
    SOURCE_REF="curl-${VERSION//./_}"
  fi
elif [[ -z "$VERSION" ]]; then
  VERSION="${SOURCE_REF#curl-}"
  VERSION="${VERSION//_/.}"
fi

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"
git clone --filter=blob:none --branch "$SOURCE_REF" --depth=1 "$SOURCE_REPO" "$WORK/curl"

# curl 8.15+ removed the native Secure Transport backend. Until Mosaic ships
# an external TLS provider, reject those sources rather than silently building
# a curl that cannot perform HTTPS requests on iOS.
if ! grep -q 'CURL_USE_SECTRANSP' "$WORK/curl/CMakeLists.txt"; then
  echo "curl $VERSION does not provide the Secure Transport backend required by Mosaic iOS" >&2
  exit 1
fi

cat > "$WORK/CMakeLists.txt" <<EOF
cmake_minimum_required(VERSION 3.28)
project(MosaicCurlRuntime LANGUAGES C CXX)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_STATIC_LIBS ON CACHE BOOL "" FORCE)
set(BUILD_CURL_EXE ON CACHE BOOL "" FORCE)
set(CURL_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CURL_USE_SECTRANSP ON CACHE BOOL "" FORCE)
set(CURL_USE_OPENSSL OFF CACHE BOOL "" FORCE)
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
  "$ROOT/src/runtime/providers/curl/CurlToolEntry.c"
  "$ROOT/src/compatibility/shims/ios/system/MosaicPathTranslation.c"
  "$ROOT/src/compatibility/shims/ios/system/MosaicPathCompat.c")
target_compile_features(MosaicCurlProvider PRIVATE cxx_std_20)
target_compile_options(MosaicCurlProvider PRIVATE -O3 -fvisibility=hidden)
target_compile_definitions(MosaicCurlProvider PRIVATE HAVE_CONFIG_H MOSAIC_CURL_RUNTIME_VERSION=\"$VERSION\")
target_include_directories(MosaicCurlProvider PRIVATE
  "$ROOT/src/runtime/include"
  "$ROOT/src/runtime/providers/common"
  "$WORK/curl/src"
  "\${CMAKE_CURRENT_BINARY_DIR}/curl-build/src"
  "$WORK/curl/lib"
  "$WORK/curl/lib/curlx"
  "$WORK/curl/include"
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
[[ -n "$PROVIDER" ]] || { echo "CurlProvider.dylib not found" >&2; exit 1; }

PACKAGE="$WORK/package"
mkdir -p "$PACKAGE/lib"
cp "$PROVIDER" "$PACKAGE/lib/CurlProvider.dylib"

ZIP="$OUT/curl-$VERSION-ios-arm64.zip"
rm -f "$ZIP"
(
  cd "$PACKAGE"
  /usr/bin/zip -qry "$ZIP" .
)

printf 'MOSAIC_CURL_VERSION=%s\n' "$VERSION"
printf 'MOSAIC_CURL_PACKAGE=%s\n' "$ZIP"
