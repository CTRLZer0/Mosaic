#!/bin/bash
set -euo pipefail

# Real-device acceptance gate for PR #25's generic hosted system-WebKit path.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEVICE="${MOSAIC_DEVICE:-93B96BA7-4B50-5AC9-A4D8-E6C989A91170}"
FIXTURE_BUILD="${MOSAIC_WEBKIT_FIXTURE_BUILD:-$ROOT/build-hosted-webkit-smoke}"
ARTIFACT_ROOT="${MOSAIC_TEST_ARTIFACTS:-/tmp/mosaic-hosted-webkit-device/$(date +%Y%m%d-%H%M%S)}"
BUILD_HOST=1
BUILD_FIXTURES=1
TIMEOUT=180

usage() {
    echo "Usage: scripts/test_hosted_webkit_device.sh [--device UDID] [--no-build-host] [--no-build-fixtures] [--timeout SECONDS]"
}

while (($# > 0)); do
    case "$1" in
        --device) DEVICE="${2:?missing device identifier}"; shift 2 ;;
        --no-build-host) BUILD_HOST=0; shift ;;
        --no-build-fixtures) BUILD_FIXTURES=0; shift ;;
        --timeout) TIMEOUT="${2:?missing timeout}"; shift 2 ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; usage >&2; exit 2 ;;
    esac
done

mkdir -p "$ARTIFACT_ROOT"
if [[ "$BUILD_FIXTURES" == "1" ]]; then
    "$ROOT/scripts/build_hosted_webkit_smoke_fixtures.sh" "$FIXTURE_BUILD" \
        >"$ARTIFACT_ROOT/fixture-build.log" 2>&1
fi

if [[ "$BUILD_HOST" == "1" ]]; then
    MOSAIC_SKIP_DEVICE_LAUNCH=1 "$ROOT/scripts/build_mobile_host.sh" "$DEVICE" \
        >"$ARTIFACT_ROOT/host-build.log" 2>&1
fi

run_fixture() {
    local name="$1"
    local app="$2"
    local marker="$3"
    local output="$ARTIFACT_ROOT/$name"
    if [[ ! -d "$app" ]]; then
        echo "missing fixture bundle: $app" >&2
        return 1
    fi
    MOSAIC_TEST_ARTIFACTS="$output" "$ROOT/scripts/test_mobile_apps.sh" \
        --device "$DEVICE" \
        --no-build \
        --only-new-app "$app" \
        --require-log-marker "$marker" \
        --timeout "$TIMEOUT"

    local screenshot
    screenshot="$(find "$output" -name screenshot.png -type f -size +1024c -print -quit)"
    if [[ -z "$screenshot" ]]; then
        echo "$name did not produce a non-empty on-device screenshot" >&2
        return 1
    fi
}

status=0
run_fixture objective-c "$FIXTURE_BUILD/MosaicWKWebViewSmoke.app" \
    "HOSTED_WEBKIT_SMOKE_READY objective-c" || status=1
run_fixture wry "$FIXTURE_BUILD/MosaicWrySmoke.app" \
    "HOSTED_WEBKIT_SMOKE_READY wry" || status=1

python3 - "$ARTIFACT_ROOT" <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
results = {}
for name in ("objective-c", "wry"):
    summary = root / name / "summary.json"
    results[name] = json.loads(summary.read_text()) if summary.is_file() else []
(root / "summary.json").write_text(json.dumps(results, indent=2) + "\n")
print(json.dumps(results, indent=2))
PY

echo "Hosted WebKit device artifacts: $ARTIFACT_ROOT"
exit "$status"
