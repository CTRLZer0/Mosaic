#!/bin/bash
# Mosaic — LLVM/Clang Darwin ARM64 toolchain builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Builds an upstream LLVM/Clang/lld package consumable by Mosaic.
# Changelog:
# - 2026-08-29: keep the complete installed bin/lib runtime tree for driver subtools.
# - 2026-08-29: initial builder.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${MOSAIC_LLVM_VERSION:-23.1.0}"
REF="${MOSAIC_LLVM_REF:-llvmorg-$VERSION}"
WORK="${MOSAIC_RUNTIME_WORK:-$ROOT/.build/runtime-clang}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
JOBS="${MOSAIC_BUILD_JOBS:-$(sysctl -n hw.logicalcpu 2>/dev/null || echo 4)}"

command -v git >/dev/null
command -v cmake >/dev/null
command -v ninja >/dev/null
command -v xcrun >/dev/null

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"
git clone --filter=blob:none --branch "$REF" --depth=1 \
  https://github.com/llvm/llvm-project.git "$WORK/llvm-project"

MACOS_SDK="$(xcrun --sdk macosx --show-sdk-path)"
cmake -S "$WORK/llvm-project/llvm" -B "$WORK/build" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX="$WORK/tree" \
  -DCMAKE_OSX_ARCHITECTURES=arm64 \
  -DCMAKE_OSX_SYSROOT="$MACOS_SDK" \
  -DLLVM_ENABLE_PROJECTS="clang;lld" \
  -DLLVM_TARGETS_TO_BUILD=AArch64 \
  -DLLVM_ENABLE_ASSERTIONS=OFF \
  -DLLVM_ENABLE_TERMINFO=OFF \
  -DLLVM_ENABLE_ZSTD=OFF \
  -DLLVM_ENABLE_LIBXML2=OFF \
  -DLLVM_ENABLE_ZLIB=OFF \
  -DLLVM_INCLUDE_TESTS=OFF \
  -DLLVM_INCLUDE_EXAMPLES=OFF \
  -DLLVM_INCLUDE_BENCHMARKS=OFF \
  -DCLANG_INCLUDE_TESTS=OFF \
  -DLLVM_BUILD_TOOLS=ON
cmake --build "$WORK/build" --parallel "$JOBS"
cmake --install "$WORK/build" --strip

# Do not prune bin/: Clang's driver, lld and language frontends discover and
# launch sibling LLVM tools by name. Keeping the complete runtime tool set is
# both more compatible and easier to update than maintaining a fragile list.
# Headers/CMake development metadata are not required for executing the tools;
# Clang resource headers under lib/clang remain part of the package.
rm -rf "$WORK/tree/include" "$WORK/tree/share" "$WORK/tree/lib/cmake"

export MOSAIC_PACKAGE_ID="org.mosaic.toolchain.clang"
export MOSAIC_PACKAGE_VERSION="$VERSION"
export MOSAIC_PACKAGE_TREE="$WORK/tree"
export MOSAIC_RUNTIME_OUTPUT="$OUT"
export MOSAIC_PACKAGE_OUTPUT_NAME="clang-$VERSION-ios-arm64.zip"
"$ROOT/scripts/package_darwin_cli_runtime.sh"
