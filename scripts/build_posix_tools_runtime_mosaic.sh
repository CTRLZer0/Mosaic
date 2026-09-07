#!/bin/bash
# Mosaic — portable POSIX tools package builder.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: Builds a Darwin ARM64 utility set from upstream Toybox + One True Awk,
#         then wraps the commands with Mosaic's GenericDarwinCLIProvider.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TOYBOX_VERSION="${MOSAIC_TOYBOX_VERSION:-0.8.14}"
AWK_REF="${MOSAIC_ONETRUEAWK_REF:-5739fd79bcfc75ba7526773d0cf634521f8aca3c}"
AWK_VERSION_DATE="${MOSAIC_ONETRUEAWK_VERSION_DATE:-20260426}"
PACKAGE_REVISION="${MOSAIC_POSIX_TOOLS_REVISION:-20}"
[[ "$PACKAGE_REVISION" =~ ^[0-9]+$ ]] || {
  echo "MOSAIC_POSIX_TOOLS_REVISION must be numeric" >&2
  exit 1
}
VERSION="${MOSAIC_POSIX_TOOLS_VERSION:-${TOYBOX_VERSION}.${AWK_VERSION_DATE}.${PACKAGE_REVISION}}"
WORK="${MOSAIC_RUNTIME_WORK:-$ROOT/.build/runtime-posix-tools}"
OUT="${MOSAIC_RUNTIME_OUTPUT:-$ROOT/.build/runtime-packages}"
TREE="$WORK/tree"

command -v git >/dev/null
command -v make >/dev/null
command -v clang >/dev/null
command -v file >/dev/null
[[ "$(uname -s)" == "Darwin" ]] || { echo "POSIX tools must be built on macOS" >&2; exit 1; }
[[ "$(uname -m)" == "arm64" ]] || { echo "POSIX tools require an ARM64 macOS builder" >&2; exit 1; }

rm -rf "$WORK"
mkdir -p "$WORK" "$TREE/bin" "$TREE/share/licenses/toybox" "$TREE/share/licenses/awk" "$OUT"

git clone --depth 1 --branch "$TOYBOX_VERSION" https://github.com/landley/toybox.git "$WORK/toybox"
(
  cd "$WORK/toybox"
  patch -p1 < "$ROOT/patches/toybox-embedded-return.patch"
  patch -p1 < "$ROOT/patches/toybox-mosaic-spawn.patch"
  # Upstream's macOS miniconfig omits `tr`, even though Mosaic publishes it as
  # part of the bootstrap POSIX surface. Keep upstream immutable: derive a
  # Mosaic-specific miniconfig and explicitly enable the one audited applet.
  cp scripts/macos_miniconfig scripts/mosaic_macos_miniconfig
  printf '\nCONFIG_TR=y\n' >> scripts/mosaic_macos_miniconfig
  # use.sh first creates its hermetic prerequisites and then builds the selected
  # multicall binary on the ARM64 host.
  scripts/prereq/use.sh scripts/mosaic_macos_miniconfig
)
TOYBOX="$WORK/toybox/toybox"
[[ -x "$TOYBOX" ]] || { echo "toybox build did not produce an executable" >&2; exit 1; }
file "$TOYBOX" | grep -q 'arm64' || { echo "toybox is not ARM64" >&2; exit 1; }

# Keep the bootstrap surface intentionally useful but bounded. Each command is
# materialized as a regular Mach-O because ZIP symlink semantics and iOS signing
# are more deterministic that way. ZIP compression deduplicates most bytes.
TOYBOX_COMMANDS=(
  find fold sed sha256sum sleep kill xargs grep cut tr mktemp
  head tail sort uniq wc tee cksum md5sum sha1sum timeout
)
# flock's descriptor mode requires arbitrary inherited descriptors, which the
# current shell/broker ABI does not transport. Do not advertise that command
# until it can keep the caller's lock alive; installers can use mkdir locking.
# Refuse to publish a command that the multicall image does not actually
# contain. This catches config/manifest drift before it can reach an iPad.
TOYBOX_APPLETS="$("$TOYBOX" --long | tr ' ' '\n' | sed 's#^.*/##' | sort -u)"
for command in "${TOYBOX_COMMANDS[@]}"; do
  if ! grep -qx "$command" <<<"$TOYBOX_APPLETS"; then
    echo "Toybox applet advertised but not compiled: $command" >&2
    exit 1
  fi
  cp "$TOYBOX" "$TREE/bin/$command"
done
cp "$WORK/toybox/LICENSE" "$TREE/share/licenses/toybox/LICENSE"

git clone https://github.com/onetrueawk/awk.git "$WORK/awk"
(
  cd "$WORK/awk"
  git checkout --detach "$AWK_REF"
  make clean >/dev/null 2>&1 || true
  make CC=clang CFLAGS='-O3 -DNDEBUG -arch arm64'
)
AWK="$WORK/awk/a.out"
[[ -x "$AWK" ]] || { echo "One True Awk build did not produce a.out" >&2; exit 1; }
file "$AWK" | grep -q 'arm64' || { echo "awk is not ARM64" >&2; exit 1; }
cp "$AWK" "$TREE/bin/awk"
cp "$WORK/awk/LICENSE" "$TREE/share/licenses/awk/LICENSE"

export MOSAIC_PACKAGE_ID="org.mosaic.runtime.posix-tools"
# These bootstrap utilities finish their work before main returns. Release
# their image after each invocation so process-lifetime globals cannot leak.
export MOSAIC_PACKAGE_SYNCHRONOUS_TOOLS=1
export MOSAIC_PACKAGE_VERSION="$VERSION"
export MOSAIC_PACKAGE_TREE="$TREE"
export MOSAIC_PACKAGE_OUTPUT_NAME="posix-tools-$VERSION-ios-arm64.zip"
export MOSAIC_RUNTIME_OUTPUT="$OUT"
ZIP="$(bash "$ROOT/scripts/package_darwin_cli_runtime.sh")"

echo "POSIX tools runtime package: $ZIP"
echo "Version: $VERSION"
echo "Toybox: $TOYBOX_VERSION"
echo "One True Awk: $AWK_REF"
echo "MOSAIC_POSIX_TOOLS_PACKAGE=$ZIP"
echo "MOSAIC_POSIX_TOOLS_VERSION=$VERSION"
