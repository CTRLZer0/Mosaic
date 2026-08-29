#!/bin/bash
# Mosaic — unified runtime/toolchain catalog package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Normalizes package metadata for curl/Node/Python/Bun/Clang/Rust publishing.
# Changelog:
# - 2026-08-29: classify packages for developer/end-user onboarding.
# - 2026-08-29: derive generic toolchain commands directly from packaged bin/ entries.
# - 2026-08-29: initial builder.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PACKAGE="${1:?usage: build_catalog_package.sh curl|node|python|bun|clang|rust}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
mkdir -p "$OUT"
BEFORE="$(mktemp)"
AFTER="$(mktemp)"
trap 'rm -f "$BEFORE" "$AFTER"' EXIT
find "$OUT" -maxdepth 1 -type f -name '*.zip' -print | sort > "$BEFORE"

case "$PACKAGE" in
  curl)   "$ROOT/scripts/build_curl_runtime_ios.sh" ;;
  node)   "$ROOT/scripts/build_node_runtime_ios.sh" ;;
  python) "$ROOT/scripts/build_python_runtime_ios.sh" ;;
  bun)    "$ROOT/scripts/build_bun_runtime_ios.sh" ;;
  clang)  "$ROOT/scripts/build_clang_toolchain_mosaic.sh" ;;
  rust)   "$ROOT/scripts/build_rust_toolchain_mosaic.sh" ;;
  *) echo "unsupported package: $PACKAGE" >&2; exit 2 ;;
esac

find "$OUT" -maxdepth 1 -type f -name '*.zip' -print | sort > "$AFTER"
ARTIFACT="$(comm -13 "$BEFORE" "$AFTER" | tail -n 1)"
if [[ -z "$ARTIFACT" ]]; then
  ARTIFACT="$(find "$OUT" -maxdepth 1 -type f -name "$PACKAGE-*-ios-arm64.zip" -print0 \
    | xargs -0 ls -1t 2>/dev/null | head -n 1 || true)"
fi
[[ -n "$ARTIFACT" ]] || { echo "package artifact not found" >&2; exit 1; }

BASE="$(basename "$ARTIFACT")"
VERSION="${BASE#${PACKAGE}-}"
VERSION="${VERSION%-ios-arm64.zip}"

commands_from_bin() {
  python3 - "$ARTIFACT" <<'PY'
import re, sys, zipfile
safe = re.compile(r'^[A-Za-z0-9._+\-]+$')
with zipfile.ZipFile(sys.argv[1]) as zf:
    names = set()
    for item in zf.infolist():
        name = item.filename.rstrip('/')
        if not name.startswith('bin/') or '/' in name[4:] or not name[4:]:
            continue
        command = name[4:]
        if safe.fullmatch(command):
            names.add(command)
print(','.join(sorted(names)))
PY
}

case "$PACKAGE" in
  curl)
    ID="org.mosaic.runtime.curl"; KIND="curl"; CATEGORY="utility"; AUDIENCE="all"; CHANNEL="stable"
    COMMANDS="curl"; ENTRY="lib/CurlProvider.dylib"; DEPENDS=""; BOOTSTRAP=1; AUTO=1 ;;
  node)
    ID="org.mosaic.runtime.node"; KIND="node"; CATEGORY="runtime"; AUDIENCE="developer"; CHANNEL="lts"
    COMMANDS="node,nodejs,npm,npx"; ENTRY="lib/NodeProvider.dylib"; DEPENDS=""; BOOTSTRAP=0; AUTO=0 ;;
  python)
    ID="org.mosaic.runtime.python"; KIND="python"; CATEGORY="runtime"; AUDIENCE="developer"; CHANNEL="stable"
    COMMANDS="python,python3,pip,pip3"; ENTRY="lib/CPythonProvider.dylib"; DEPENDS=""; BOOTSTRAP=0; AUTO=0 ;;
  bun)
    ID="org.mosaic.runtime.bun"; KIND="bun"; CATEGORY="runtime"; AUDIENCE="developer"; CHANNEL="stable"
    COMMANDS="bun,bunx"; ENTRY="lib/BunProvider.dylib"; DEPENDS=""; BOOTSTRAP=0; AUTO=0 ;;
  clang)
    ID="org.mosaic.toolchain.clang"; KIND="clang"; CATEGORY="compiler"; AUDIENCE="developer"; CHANNEL="stable"
    COMMANDS="$(commands_from_bin)"; ENTRY="lib/GenericDarwinCLIProvider.dylib"
    DEPENDS=""; BOOTSTRAP=0; AUTO=0 ;;
  rust)
    ID="org.mosaic.toolchain.rust"; KIND="rustup"; CATEGORY="toolchain"; AUDIENCE="developer"; CHANNEL="stable"
    COMMANDS="$(commands_from_bin)"; ENTRY="lib/GenericDarwinCLIProvider.dylib"
    DEPENDS="org.mosaic.toolchain.clang"; BOOTSTRAP=0; AUTO=0 ;;
esac

[[ -n "$COMMANDS" ]] || { echo "package exposes no commands" >&2; exit 1; }

printf 'MOSAIC_PACKAGE_FILE=%s\n' "$ARTIFACT"
printf 'MOSAIC_PACKAGE_VERSION=%s\n' "$VERSION"
printf 'MOSAIC_PACKAGE_ID=%s\n' "$ID"
printf 'MOSAIC_PACKAGE_KIND=%s\n' "$KIND"
printf 'MOSAIC_PACKAGE_CATEGORY=%s\n' "$CATEGORY"
printf 'MOSAIC_PACKAGE_AUDIENCE=%s\n' "$AUDIENCE"
printf 'MOSAIC_PACKAGE_CHANNEL=%s\n' "$CHANNEL"
printf 'MOSAIC_PACKAGE_COMMANDS=%s\n' "$COMMANDS"
printf 'MOSAIC_PACKAGE_ENTRY=%s\n' "$ENTRY"
printf 'MOSAIC_PACKAGE_DEPENDS=%s\n' "$DEPENDS"
printf 'MOSAIC_PACKAGE_BOOTSTRAP=%s\n' "$BOOTSTRAP"
printf 'MOSAIC_PACKAGE_AUTO_UPDATE=%s\n' "$AUTO"
