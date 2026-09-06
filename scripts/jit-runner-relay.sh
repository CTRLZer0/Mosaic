#!/bin/bash
# Wait for a Mosaic runner extension and relay its iOS 26 TXM JIT calls through
# Apple's Mac-side debugserver connection. No on-device packet-tunnel is needed.
set -euo pipefail

DEVICE="${1:?usage: jit-runner-relay.sh <device-id> [timeout-seconds]}"
TIMEOUT="${2:-35}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
LLDB="$(xcrun -f lldb)"
SNAPSHOT="$(mktemp /tmp/mosaic-jit-relay-processes.XXXXXX.json)"
trap 'rm -f "$SNAPSHOT"' EXIT

echo "[MosaicJITRelay] waiting for MosaicAOTSlot on $DEVICE"
DEADLINE=$((SECONDS + TIMEOUT))
PID=""
NAME=""
while (( SECONDS < DEADLINE )); do
    xcrun devicectl device info processes --device "$DEVICE" \
        --json-output "$SNAPSHOT" --quiet >/dev/null 2>&1 || true
    MATCH=$(python3 - "$SNAPSHOT" <<'PY'
import json, pathlib, sys
try:
    root = json.load(open(sys.argv[1], encoding="utf-8"))
except (OSError, ValueError):
    root = {}
for item in root.get("result", {}).get("runningProcesses", []):
    executable = str(item.get("executable", ""))
    leaf = pathlib.PurePosixPath(executable).name
    if leaf.startswith("MosaicAOTSlot"):
        print(item.get("processIdentifier", ""), leaf)
        break
PY
    )
    if [[ -n "$MATCH" ]]; then
        read -r PID NAME <<<"$MATCH"
    fi
    if [[ -n "$PID" ]]; then
        break
    fi
    sleep 0.1
done

if [[ -z "$PID" ]]; then
    echo "[MosaicJITRelay] no runner appeared before timeout" >&2
    exit 2
fi

echo "[MosaicJITRelay] attaching to $NAME pid=$PID"
COMMAND_FILE="$(mktemp /tmp/mosaic-jit-relay-lldb.XXXXXX)"
trap 'rm -f "$SNAPSHOT" "$COMMAND_FILE"' EXIT
cat >"$COMMAND_FILE" <<EOF
settings set auto-confirm true
device select $DEVICE
device process attach -p $PID
command script import $ROOT/scripts/mosaic_jit_lldb.py
mosaic-jit-relay $PID
quit
EOF
"$LLDB" -b -s "$COMMAND_FILE"
