#!/bin/bash
# Mosaic — Rust stable Darwin ARM64 toolchain builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Packages official Rust stable binaries with Mosaic's rustup-compatible frontend.
# Changelog: 2026-08-29 — initial builder.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${MOSAIC_RUST_VERSION:-1.98.0}"
RUSTUP_COMPAT_VERSION="${MOSAIC_RUSTUP_VERSION:-1.29.0}"
WORK="${MOSAIC_RUNTIME_WORK:-$ROOT/.build/runtime-rust}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
URL="${MOSAIC_RUST_DIST_URL:-https://static.rust-lang.org/dist/rust-${VERSION}-aarch64-apple-darwin.tar.xz}"

command -v curl >/dev/null
command -v tar >/dev/null
command -v xcrun >/dev/null

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"
curl --fail --location --retry 3 --output "$WORK/rust.tar.xz" "$URL"
tar -xJf "$WORK/rust.tar.xz" -C "$WORK"
DIST="$(find "$WORK" -maxdepth 1 -type d -name 'rust-*-aarch64-apple-darwin' -print -quit)"
[[ -n "$DIST" && -x "$DIST/install.sh" ]] || { echo "Rust installer not found" >&2; exit 1; }

mkdir -p "$WORK/tree"
"$DIST/install.sh" --prefix="$WORK/tree" --without=rust-docs

# Replace desktop rustup ownership with a compatibility frontend that keeps
# executable updates inside Mosaic's verified/signing package pipeline.
MACOS_SDK="$(xcrun --sdk macosx --show-sdk-path)"
CXX="$(xcrun --sdk macosx --find clang++)"
"$CXX" -std=c++20 -O2 -DNDEBUG -arch arm64 -isysroot "$MACOS_SDK" \
  "$ROOT/src/runtime/providers/rustup-shim/RustupCompatMain.cpp" \
  -DMOSAIC_RUSTUP_COMPAT_VERSION=\"$RUSTUP_COMPAT_VERSION\" \
  -DMOSAIC_RUST_TOOLCHAIN_VERSION=\"$VERSION\" \
  -o "$WORK/tree/bin/rustup"

export MOSAIC_PACKAGE_ID="org.mosaic.toolchain.rust"
export MOSAIC_PACKAGE_VERSION="$VERSION"
export MOSAIC_PACKAGE_TREE="$WORK/tree"
export MOSAIC_RUNTIME_OUTPUT="$OUT"
export MOSAIC_PACKAGE_OUTPUT_NAME="rust-$VERSION-ios-arm64.zip"
"$ROOT/scripts/package_darwin_cli_runtime.sh"
