#!/bin/bash
# Mosaic — CPython iOS runtime package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Builds the official CPython iOS framework and packages provider, stdlib and pip.
# Changelog:
# - 2026-08-29: package CPython's own bundled pip wheel for offline first-run pip.
# - 2026-08-29: initial reproducible builder.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${MOSAIC_PYTHON_VERSION:-3.14.7}"
SOURCE_REF="${MOSAIC_PYTHON_SOURCE_REF:-v$VERSION}"
SOURCE_REPO="${MOSAIC_PYTHON_SOURCE_REPO:-https://github.com/python/cpython.git}"
WORK="${MOSAIC_RUNTIME_WORK:-$ROOT/.build/runtime-python}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
DEPLOYMENT_TARGET="${MOSAIC_IOS_DEPLOYMENT_TARGET:-17.4}"

command -v git >/dev/null
command -v xcrun >/dev/null
command -v python3 >/dev/null
command -v zip >/dev/null

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"
git clone --filter=blob:none --branch "$SOURCE_REF" --depth=1 "$SOURCE_REPO" "$WORK/cpython"

(
  cd "$WORK/cpython"
  # CPython 3.14+ ships the official Apple orchestrator. It builds the host
  # interpreter, iOS device/simulator frameworks, dependencies and XCFramework.
  python3 Platforms/Apple build iOS --clean
)

XCFRAMEWORK="$(find "$WORK/cpython/cross-build" -name Python.xcframework -type d -print -quit)"
if [[ -z "$XCFRAMEWORK" ]]; then
  echo "Python.xcframework not found after official iOS build" >&2
  exit 1
fi

DEVICE_SLICE="$XCFRAMEWORK/ios-arm64"
if [[ ! -d "$DEVICE_SLICE/Python.framework" ]]; then
  DEVICE_SLICE="$(find "$XCFRAMEWORK" -maxdepth 1 -type d -name 'ios-arm64*' -print -quit)"
fi
if [[ -z "$DEVICE_SLICE" || ! -d "$DEVICE_SLICE/Python.framework" ]]; then
  echo "iOS arm64 Python.framework slice not found" >&2
  exit 1
fi

PACKAGE="$WORK/package"
mkdir -p "$PACKAGE/lib" "$PACKAGE/Frameworks" "$PACKAGE/python/site-packages"
cp -R "$DEVICE_SLICE/Python.framework" "$PACKAGE/Frameworks/Python.framework"
if [[ -d "$DEVICE_SLICE/lib" ]]; then
  cp -R "$DEVICE_SLICE/lib" "$PACKAGE/python/lib"
else
  LIBDIR="$(find "$WORK/cpython/cross-build" -path '*iphoneos*' -type d -name lib -print -quit)"
  if [[ -z "$LIBDIR" ]]; then
    echo "CPython iOS standard library not found" >&2
    exit 1
  fi
  cp -R "$LIBDIR" "$PACKAGE/python/lib"
fi

# Use the wheel shipped by this exact CPython source tree rather than fetching
# a moving pip release. pip itself is pure Python; native package extensions
# still need iOS-compatible wheels/frameworks at install time.
PIP_WHEEL="$(find "$WORK/cpython/Lib/ensurepip/_bundled" -name 'pip-*.whl' -type f -print -quit)"
if [[ -n "$PIP_WHEEL" ]]; then
  python3 - "$PIP_WHEEL" "$PACKAGE/python/site-packages" <<'PY'
from pathlib import Path
import sys, zipfile
wheel, target = map(Path, sys.argv[1:])
with zipfile.ZipFile(wheel) as archive:
    archive.extractall(target)
PY
else
  echo "warning: CPython source did not contain a bundled pip wheel; pip aliases will require user bootstrap" >&2
fi

SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
CXX="$(xcrun --sdk iphoneos --find clang++)"
"$CXX" \
  -std=c++20 -O3 -DNDEBUG -fvisibility=hidden \
  -arch arm64 -isysroot "$SDK" -miphoneos-version-min="$DEPLOYMENT_TARGET" \
  -I"$ROOT/src/runtime/include" \
  -I"$ROOT/src/runtime/providers/common" \
  -I"$PACKAGE/Frameworks/Python.framework/Headers" \
  -F"$PACKAGE/Frameworks" \
  -dynamiclib "$ROOT/src/runtime/providers/cpython/CPythonProvider.cpp" \
  -framework Python \
  -Wl,-rpath,@loader_path/../Frameworks \
  -Wl,-install_name,@rpath/CPythonProvider.dylib \
  -DMOSAIC_PYTHON_RUNTIME_VERSION=\"$VERSION\" \
  -o "$PACKAGE/lib/CPythonProvider.dylib"

ZIP="$OUT/python-$VERSION-ios-arm64.zip"
rm -f "$ZIP"
(
  cd "$PACKAGE"
  /usr/bin/zip -qry "$ZIP" .
)

echo "CPython runtime package: $ZIP"
echo "Version: $VERSION"
echo "Entry: lib/CPythonProvider.dylib"
echo "Commands: python,python3,pip,pip3"
