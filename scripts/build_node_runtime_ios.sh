#!/bin/bash
# Mosaic — Node.js iOS runtime package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Builds a recent nodejs-mobile ARM64 framework and packages the Mosaic provider + npm.
# Changelog: 2026-08-29 — initial reproducible builder.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
WORK="${MOSAIC_RUNTIME_WORK:-$ROOT/.build/runtime-node}"
SOURCE_REPO="${MOSAIC_NODE_SOURCE_REPO:-https://github.com/ybaelli/nodejs-mobile.git}"
SOURCE_REF="${MOSAIC_NODE_SOURCE_REF:-4608d3c670cf37b383dbe631de4992cf23da46e0}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
DEPLOYMENT_TARGET="${MOSAIC_IOS_DEPLOYMENT_TARGET:-17.4}"

command -v git >/dev/null
command -v xcrun >/dev/null
command -v zip >/dev/null

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"
git clone --filter=blob:none "$SOURCE_REPO" "$WORK/node"
git -C "$WORK/node" fetch --depth=1 origin "$SOURCE_REF"
git -C "$WORK/node" checkout --detach FETCH_HEAD

(
  cd "$WORK/node"
  ./tools/ios_framework_prepare.sh arm64
)

FRAMEWORK="$(find "$WORK/node" -path '*Release-iphoneos/NodeMobile.framework' -type d -print -quit)"
if [[ -z "$FRAMEWORK" ]]; then
  echo "NodeMobile.framework not found after iOS ARM64 build" >&2
  exit 1
fi

VERSION="$(python3 - "$WORK/node/src/node_version.h" <<'PY'
import re, sys
text=open(sys.argv[1], encoding='utf-8').read()
def n(name):
    m=re.search(rf'^#define {name} (\d+)$', text, re.M)
    if not m: raise SystemExit(f'missing {name}')
    return m.group(1)
print('.'.join([n('NODE_MAJOR_VERSION'), n('NODE_MINOR_VERSION'), n('NODE_PATCH_VERSION')]))
PY
)"

PACKAGE="$WORK/package"
mkdir -p "$PACKAGE/lib" "$PACKAGE/Frameworks" "$PACKAGE/Resources"
cp -R "$FRAMEWORK" "$PACKAGE/Frameworks/NodeMobile.framework"

# npm is source data/JS and therefore independently updateable with the Node package.
if [[ ! -d "$WORK/node/deps/npm" ]]; then
  echo "node source has no deps/npm tree" >&2
  exit 1
fi
cp -R "$WORK/node/deps/npm" "$PACKAGE/Resources/npm"

SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
CXX="$(xcrun --sdk iphoneos --find clang++)"
"$CXX" \
  -std=c++20 -O3 -DNDEBUG -fvisibility=hidden \
  -arch arm64 -isysroot "$SDK" -miphoneos-version-min="$DEPLOYMENT_TARGET" \
  -I"$ROOT/src/runtime/include" \
  -I"$ROOT/src/runtime/providers/common" \
  -F"$PACKAGE/Frameworks" \
  -dynamiclib "$ROOT/src/runtime/providers/node-mobile/NodeMobileProvider.cpp" \
  -framework NodeMobile \
  -Wl,-rpath,@loader_path/../Frameworks \
  -Wl,-install_name,@rpath/NodeProvider.dylib \
  -DMOSAIC_NODE_RUNTIME_VERSION=\"$VERSION\" \
  -o "$PACKAGE/lib/NodeProvider.dylib"

ZIP="$OUT/node-$VERSION-ios-arm64.zip"
rm -f "$ZIP"
(
  cd "$PACKAGE"
  /usr/bin/zip -qry "$ZIP" .
)

echo "Node.js runtime package: $ZIP"
echo "Version: $VERSION"
echo "Entry: lib/NodeProvider.dylib"
echo "Commands: node,nodejs,npm,npx"
