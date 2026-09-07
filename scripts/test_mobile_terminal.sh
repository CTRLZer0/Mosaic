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

echo "Artifacts: $ARTIFACT_ROOT"
echo "Preparazione test sul dispositivo ${DEVICE}…"
LAUNCH_ENV=(
    MOSAIC_AUTOTEST_RUN_ID="$RUN_ID"
    MOSAIC_AUTOTEST_TERMINAL_COMMAND="$COMMAND"
    MOSAIC_SKIP_DEVICE_LAUNCH=0
)
if [ "${MOSAIC_AUTOTEST_SKIP_BOOTSTRAP_REPAIR:-0}" = "1" ]; then
    LAUNCH_ENV+=(MOSAIC_AUTOTEST_SKIP_BOOTSTRAP_REPAIR=1)
fi
if [ "${MOSAIC_AUTOTEST_TERMINAL_PTY:-0}" = "1" ]; then
    LAUNCH_ENV+=(MOSAIC_AUTOTEST_TERMINAL_PTY=1)
fi
if [ "${MOSAIC_TERMINAL_NO_BUILD:-0}" = "1" ]; then
    launch_environment=$(python3 - "$RUN_ID" "$COMMAND" <<'PYENV'
import json, os, sys
values = {"MOSAIC_AUTOTEST_RUN_ID": sys.argv[1],
          "MOSAIC_AUTOTEST_TERMINAL_COMMAND": sys.argv[2]}
if os.environ.get("MOSAIC_AUTOTEST_SKIP_BOOTSTRAP_REPAIR") == "1":
    values["MOSAIC_AUTOTEST_SKIP_BOOTSTRAP_REPAIR"] = "1"
if os.environ.get("MOSAIC_AUTOTEST_TERMINAL_PTY") == "1":
    values["MOSAIC_AUTOTEST_TERMINAL_PTY"] = "1"
print(json.dumps(values))
PYENV
    )
    xcrun devicectl device process launch --device "$DEVICE" --terminate-existing \
        --environment-variables "$launch_environment" dev.mosaic.Mobile >"$BUILD_LOG" 2>&1
else
    if ! env "${LAUNCH_ENV[@]}" \
         bash "$ROOT/scripts/build_mobile_host.sh" "$DEVICE" >"$BUILD_LOG" 2>&1; then
        tail -120 "$BUILD_LOG" >&2
        exit 1
    fi
fi

TEST_TIMEOUT="${MOSAIC_TERMINAL_TEST_TIMEOUT:-60}"
if ! [[ "$TEST_TIMEOUT" =~ ^[1-9][0-9]*$ ]]; then
    echo "MOSAIC_TERMINAL_TEST_TIMEOUT must be a positive number of seconds" >&2
    exit 2
fi

echo "Attendo il report del terminale ($COMMAND)…"
for ((attempt = 0; attempt < TEST_TIMEOUT; ++attempt)); do
    if xcrun devicectl device copy from \
        --device "$DEVICE" \
        --domain-type appDataContainer \
        --domain-identifier dev.mosaic.Mobile \
        --source "Documents/Automation/${RUN_ID}-terminal.txt" \
        --destination "$REPORT" >/dev/null 2>&1; then
        echo "Report recuperato: $REPORT"
        sed -n '1,240p' "$REPORT"
        python3 - "$REPORT" <<'PYRESULT'
import pathlib, re, sys
text = pathlib.Path(sys.argv[1]).read_text(errors="replace")
match = re.search(r"^exit: (-?[0-9]+)$", text, re.MULTILINE)
if match is None:
    print("Terminal report has no exit status", file=sys.stderr)
    raise SystemExit(2)
raise SystemExit(0 if int(match[1]) == 0 else 1)
PYRESULT
        exit $?
    fi
    sleep 1
done

echo "Il report non è arrivato entro $TEST_TIMEOUT secondi. Ultimo log di build/launch:" >&2
tail -120 "$BUILD_LOG" >&2
exit 2
