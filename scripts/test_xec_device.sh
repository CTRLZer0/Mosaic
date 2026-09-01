#!/bin/bash
set -euo pipefail

# Mosaic — on-device MosaicXEC CPU benchmark.
# SPDX-License-Identifier: AGPL-3.0-only
#
# Builds an opt-in XEC-enabled host, installs it on a paired iPad, runs the
# XEC CPU benchmark, and downloads the JSON report.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEVICE="${MOSAIC_DEVICE:-93B96BA7-4B50-5AC9-A4D8-E6C989A91170}"
XEC_SOURCE="${MOSAIC_XEC_SOURCE_DIR:-$ROOT/third_party/MosaicXEC}"
BUILD_DIR="${MOSAIC_XEC_IOS_BUILD_DIR:-$ROOT/build-ios-xec-benchmark}"
ARTIFACT_ROOT="${MOSAIC_XEC_TEST_ARTIFACTS:-/tmp/mosaic-xec-device-tests/$(date +%Y%m%d-%H%M%S)}"
RUN_ID="$(date +%Y%m%d-%H%M%S)-xec"
TEAM="${MOSAIC_DEVELOPMENT_TEAM:-LR6H5GZD2U}"

if [ ! -f "$XEC_SOURCE/CMakeLists.txt" ]; then
    echo "MosaicXEC non trovato: $XEC_SOURCE" >&2
    echo "Imposta MOSAIC_XEC_SOURCE_DIR su un checkout di MosaicXEC." >&2
    exit 1
fi

for command_name in cmake xcrun python3; do
    command -v "$command_name" >/dev/null || {
        echo "comando richiesto non trovato: $command_name" >&2
        exit 1
    }
done

mkdir -p "$ARTIFACT_ROOT"
REVISION="$(git -C "$XEC_SOURCE" rev-parse --short HEAD 2>/dev/null || printf '%s' unknown)"

cmake -S "$ROOT" -B "$BUILD_DIR" -G Xcode \
    -DCMAKE_SYSTEM_NAME=iOS \
    -DCMAKE_OSX_SYSROOT=iphoneos \
    -DCMAKE_OSX_ARCHITECTURES=arm64 \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=17.0 \
    -DMOSAIC_BUILD_TESTS=OFF \
    -DMOSAIC_BUILD_EXAMPLES=OFF \
    -DMOSAIC_BUILD_HOST_TOOLS=OFF \
    -DMOSAIC_ENABLE_XEC=ON \
    -DMOSAIC_ENABLE_XEC_METAL=OFF \
    -DMOSAIC_XEC_SOURCE_DIR="$XEC_SOURCE" \
    -DMOSAIC_DEVELOPMENT_TEAM="$TEAM"

MOSAIC_IOS_BUILD_DIR="$BUILD_DIR" \
MOSAIC_AUTOTEST_XEC_BENCHMARK=1 \
MOSAIC_AUTOTEST_XEC_SOURCE_REVISION="$REVISION" \
MOSAIC_AUTOTEST_RUN_ID="$RUN_ID" \
MOSAIC_SKIP_AOT_BUILD=1 \
MOSAIC_SKIP_FILE_PROVIDER_BUILD=1 \
MOSAIC_SKIP_DEVICE_LAUNCH=1 \
    "$ROOT/scripts/build_mobile_host.sh" "$DEVICE" \
    >"$ARTIFACT_ROOT/build.log" 2>&1

environment=$(python3 - "$RUN_ID" "$REVISION" <<'PY'
import json
import os
import sys

values = {
    "MOSAIC_AUTOTEST_XEC_BENCHMARK": "1",
    "MOSAIC_AUTOTEST_XEC_SOURCE_REVISION": sys.argv[2],
    "MOSAIC_AUTOTEST_RUN_ID": sys.argv[1],
}
for name in ("MOSAIC_XEC_BENCHMARK_SAMPLES", "MOSAIC_XEC_BENCHMARK_WARMUPS"):
    if os.environ.get(name):
        values[name] = os.environ[name]
print(json.dumps(values, separators=(",", ":")))
PY
)

xcrun devicectl device process launch \
    --device "$DEVICE" \
    --terminate-existing \
    --environment-variables "$environment" \
    dev.mosaic.Mobile \
    >"$ARTIFACT_ROOT/launch.log" 2>&1

for _ in $(seq 1 90); do
    if xcrun devicectl device copy from \
        --device "$DEVICE" \
        --domain-type appDataContainer \
        --domain-identifier dev.mosaic.Mobile \
        --source "Documents/Automation/$RUN_ID-xec-benchmark.json" \
        --destination "$ARTIFACT_ROOT/xec-benchmark.json" \
        --timeout 30 --quiet >/dev/null 2>&1; then
        break
    fi
    sleep 2
done

if [ ! -s "$ARTIFACT_ROOT/xec-benchmark.json" ]; then
    echo "report XEC non ricevuto dall'iPad; controlla $ARTIFACT_ROOT/build.log e launch.log" >&2
    exit 1
fi

python3 - "$ARTIFACT_ROOT/xec-benchmark.json" <<'PY'
import json
import sys

path = sys.argv[1]
report = json.load(open(path, encoding="utf-8"))
print(json.dumps(report, indent=2, ensure_ascii=False))
if not report.get("resultsValid"):
    raise SystemExit("XEC benchmark produced invalid or mismatching results")
PY

echo "Report salvato in: $ARTIFACT_ROOT/xec-benchmark.json"
