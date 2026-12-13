#!/bin/bash
# Mosaic - OpenSSL libcrypto builder for the iOS host.
# Copyright (C) 2026 Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Provides PKCS#12 decoding for containers that Apple's
# SecPKCS12Import rejects (PBES2/AES, RC2 and other OpenSSL formats).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
VERSION="${MOSAIC_OPENSSL_VERSION:-3.5.1}"
OUT="${MOSAIC_OPENSSL_OUT:-$ROOT/.build/openssl-ios}"
DEPLOYMENT_TARGET="${MOSAIC_IOS_DEPLOYMENT_TARGET:-17.4}"

if [[ -f "$OUT/lib/libcrypto.a" && -f "$OUT/include/openssl/pkcs12.h" ]]; then
  exit 0
fi

command -v curl >/dev/null
command -v tar >/dev/null
command -v make >/dev/null
command -v xcrun >/dev/null

WORK="${MOSAIC_OPENSSL_WORK:-$ROOT/.build/openssl-ios-src}"
ARCHIVE="openssl-${VERSION}.tar.gz"
URL="https://github.com/openssl/openssl/releases/download/openssl-${VERSION}/${ARCHIVE}"

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"
curl -fsSL "$URL" -o "$WORK/$ARCHIVE"
tar -xzf "$WORK/$ARCHIVE" -C "$WORK"

SRC="$WORK/openssl-${VERSION}"
[[ -d "$SRC" ]] || { echo "OpenSSL source tree not found at $SRC" >&2; exit 1; }

export CROSS_TOP="$(xcode-select -p)/Platforms/iPhoneOS.platform/Developer"
export CROSS_SDK="iPhoneOS.sdk"
export IPHONEOS_DEPLOYMENT_TARGET="$DEPLOYMENT_TARGET"

(
  cd "$SRC"
  ./Configure ios64-cross \
    no-shared no-tests no-apps no-docs \
    --prefix="$OUT" --openssldir="$OUT/ssl" --libdir=lib
  make -j"$(sysctl -n hw.ncpu)" build_libs
  make install_dev
)

test -f "$OUT/lib/libcrypto.a"
test -f "$OUT/include/openssl/pkcs12.h"
echo "OpenSSL ${VERSION} libcrypto ready at $OUT"
