#!/bin/bash
set -euo pipefail

# Mosaic — FreeCAD physical-device frontend acceptance runner.
# Copyright (C) 2026 Mosaic contributors.
# SPDX-License-Identifier: AGPL-3.0-only
#
# The mobile-host build owns Qt QPA discovery, compilation and embedding. This
# runner only drives the strict physical-device FreeCAD acceptance path; there
# is no separate QPA preparation step and no GitHub Actions dependency.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEVICE="${MOSAIC_DEVICE:-}"
TIMEOUT="${MOSAIC_FREECAD_TIMEOUT:-240}"
NO_BUILD=0

usage() {
    cat <<'EOF'
Usage: scripts/test_freecad_frontend.sh [options]

Options:
  --device UDID       CoreDevice identifier; otherwise test_mobile_apps.sh default is used
  --no-build          Reuse the already installed/built Mosaic host
  --timeout SECONDS   FreeCAD frontend timeout (default: 240)

Normal path:
  scripts/test_freecad_frontend.sh

The Mosaic mobile-host target automatically discovers installed Qt 6.5–6.11
SDKs, builds the matching qmosaic facades and embeds them in Mosaic.app before
this test starts. Set MOSAIC_QT_SDK_ROOTS only when Qt is installed outside the
standard Qt Online Installer/Homebrew locations.

A FreeCAD PASS requires:
  - Mosaic native QPA initialized without qcocoa
  - a visible Qt QWindow backed by a non-zero IOSurface
  - QPA-scoped OpenGL IOSurface readback
  - an on-device frontend screenshot
EOF
}

while (($# > 0)); do
    case "$1" in
        --device)
            DEVICE="${2:?missing device identifier}"
            shift 2
            ;;
        --no-build)
            NO_BUILD=1
            shift
            ;;
        --timeout)
            TIMEOUT="${2:?missing timeout}"
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

command -v xcrun >/dev/null || {
    echo "required command not found: xcrun" >&2
    exit 1
}

args=(--app-id org.freecad.FreeCAD --timeout "$TIMEOUT")
if [[ -n "$DEVICE" ]]; then
    args+=(--device "$DEVICE")
fi
if [[ "$NO_BUILD" == "1" ]]; then
    args+=(--no-build)
fi

exec "$ROOT/scripts/test_mobile_apps.sh" "${args[@]}"
