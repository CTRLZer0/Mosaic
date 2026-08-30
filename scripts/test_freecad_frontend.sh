#!/bin/bash
set -euo pipefail

# Mosaic — FreeCAD physical-device frontend acceptance runner.
# Copyright (C) 2026 Mosaic contributors.
# SPDX-License-Identifier: AGPL-3.0-only
#
# Builds/reuses exact-minor native Qt QPA facades locally, makes the package
# visible to the mobile-host CMake configuration, then runs the strict FreeCAD
# acceptance path in test_mobile_apps.sh. No GitHub Actions runner is involved.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEVICE="${MOSAIC_DEVICE:-}"
PACKAGE="${MOSAIC_QT_QPA_PACKAGE_DIR:-$ROOT/build/qt-qpa-package}"
QPA_BUILD_ROOT="$ROOT/build/qt-qpa-device-xcode"
TIMEOUT="${MOSAIC_FREECAD_TIMEOUT:-240}"
NO_BUILD=0
DISCOVER=1
QT_PREFIXES=()

usage() {
    cat <<'EOF'
Usage: scripts/test_freecad_frontend.sh [options]

Options:
  --device UDID             CoreDevice identifier; otherwise test_mobile_apps.sh default is used
  --qt-prefix FAMILY=PATH   Exact Qt SDK prefix; repeatable (for example 6.8=$HOME/Qt/6.8.3/macos)
  --qt-qpa-package DIR      QPA package directory to write/reuse
  --no-discover             Reuse an existing package unless --qt-prefix is supplied
  --no-build                Reuse the already installed Mosaic host
  --timeout SECONDS         FreeCAD frontend timeout (default: 240)

With a normal local Qt installation the shortest path is simply:
  scripts/test_freecad_frontend.sh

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
        --qt-prefix)
            QT_PREFIXES+=("${2:?missing FAMILY=PATH}")
            shift 2
            ;;
        --qt-qpa-package)
            PACKAGE="${2:?missing package directory}"
            shift 2
            ;;
        --no-discover)
            DISCOVER=0
            shift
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

for command_name in cmake python3 xcrun; do
    command -v "$command_name" >/dev/null || {
        echo "required command not found: $command_name" >&2
        exit 1
    }
done

PACKAGE="$(python3 - "$PACKAGE" <<'PY'
from pathlib import Path
import sys
print(Path(sys.argv[1]).expanduser().resolve())
PY
)"

if [[ "$NO_BUILD" == "0" ]]; then
    build_args=(
        "$ROOT/tools/mosaic-qt-qpa/build_matrix.py"
        --generator Xcode
        --build-root "$QPA_BUILD_ROOT"
        --output "$PACKAGE"
    )
    if [[ "$DISCOVER" == "1" ]]; then
        build_args+=(--discover)
    fi
    for prefix in "${QT_PREFIXES[@]}"; do
        build_args+=(--qt-prefix "$prefix")
    done

    existing_facade="$(find "$PACKAGE/MosaicQtQPA" -path '*/platforms/libqmosaic.dylib' -type f -print -quit 2>/dev/null || true)"
    if [[ "$DISCOVER" == "1" ]] || ((${#QT_PREFIXES[@]} > 0)); then
        # Recompile by default so the package always reflects the current QPA
        # source instead of silently reusing a facade built before this commit.
        python3 "${build_args[@]}"
    elif [[ -z "$existing_facade" ]]; then
        echo "No packaged QPA facade is available and local Qt discovery is disabled." >&2
        echo "Pass --qt-prefix FAMILY=PATH or remove --no-discover." >&2
        exit 1
    else
        echo "[FreeCAD] reusing explicitly requested QPA package: $PACKAGE"
    fi

    manifest="$PACKAGE/MosaicQtQPA/manifest.json"
    if [[ ! -f "$manifest" ]]; then
        echo "QPA manifest missing after local preparation: $manifest" >&2
        exit 1
    fi
    python3 - "$manifest" <<'PY'
import json
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
manifest = json.loads(path.read_text(encoding="utf-8"))
families = manifest.get("built_families") or []
if not families:
    raise SystemExit("QPA package has no built Qt families")
for artifact in manifest.get("artifacts") or []:
    candidate = path.parents[1] / artifact.get("path", "")
    if not candidate.is_file() or candidate.stat().st_size == 0:
        raise SystemExit(f"QPA artifact missing: {candidate}")
print("[FreeCAD] packaged QPA families: " + ", ".join(families))
PY

    export MOSAIC_QT_QPA_PACKAGE_DIR="$PACKAGE"

    # build-ios may already have cached an empty package path. Refresh that
    # cache before build_mobile_host.sh reuses the Xcode project.
    if [[ -d "$ROOT/build-ios" ]]; then
        cmake -S "$ROOT" -B "$ROOT/build-ios" \
            -DMOSAIC_QT_QPA_PACKAGE_DIR="$PACKAGE" >/dev/null
    fi
fi

args=(--app-id org.freecad.FreeCAD --timeout "$TIMEOUT")
if [[ -n "$DEVICE" ]]; then
    args+=(--device "$DEVICE")
fi
if [[ "$NO_BUILD" == "1" ]]; then
    args+=(--no-build)
fi

exec "$ROOT/scripts/test_mobile_apps.sh" "${args[@]}"
