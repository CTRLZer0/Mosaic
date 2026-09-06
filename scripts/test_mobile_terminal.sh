#!/usr/bin/env bash
set -euo pipefail

# Installs the current Mosaic host, opens its native terminal, executes one
# command, and retrieves the report from the app container. The hook is passed
# only through the developer launch environment and is not shown in release UI.

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DEVICE="${1:-${MOSAIC_DEVICE:-}}"
if [ -z "$DEVICE" ]; then DEVICE="$(python3 "$ROOT/scripts/resolve_mobile_device.py")"; fi
COMMAND="${2:-mosaic doctor}"
RUN_ID="mosaic-terminal-$(date +%Y%m%d-%H%M%S)-$$"
ARTIFACT_ROOT="$(mktemp -d /tmp/mosaic-terminal-test.XXXXXX)"
BUILD_LOG="$ARTIFACT_ROOT/build.log"
REPORT="$ARTIFACT_ROOT/${RUN_ID}-terminal.txt"

echo "Installazione Mosaic sul dispositivo ${DEVICE}…"
LAUNCH_ENV=(
    MOSAIC_AUTOTEST_RUN_ID="$RUN_ID"
    MOSAIC_AUTOTEST_TERMINAL_COMMAND="$COMMAND"
    MOSAIC_SKIP_DEVICE_LAUNCH=0
)
if [ "${MOSAIC_AUTOTEST_SKIP_BOOTSTRAP_REPAIR:-0}" = "1" ]; then
    LAUNCH_ENV+=(MOSAIC_AUTOTEST_SKIP_BOOTSTRAP_REPAIR=1)
fi
if ! env "${LAUNCH_ENV[@]}" \
     bash "$ROOT/scripts/build_mobile_host.sh" "$DEVICE" >"$BUILD_LOG" 2>&1; then
    tail -120 "$BUILD_LOG" >&2
    exit 1
fi

echo "Attendo il report del terminale ($COMMAND)…"
for attempt in $(seq 1 60); do
    if xcrun devicectl device copy from \
        --device "$DEVICE" \
        --domain-type appDataContainer \
        --domain-identifier dev.mosaic.Mobile \
        --source "Documents/Automation/${RUN_ID}-terminal.txt" \
        --destination "$REPORT" >/dev/null 2>&1; then
        echo "Report recuperato: $REPORT"
        sed -n '1,240p' "$REPORT"
        exit 0
    fi
    sleep 1
done

echo "Il report non è arrivato entro 60 secondi. Ultimo log di build/launch:" >&2
tail -120 "$BUILD_LOG" >&2
exit 2
