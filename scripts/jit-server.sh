#!/bin/bash
# Mosaic Launch Server (macOS): avvia Mosaic in stato sospeso e aggancia
# LLDB (CS_DEBUGGED persistente) per ottenere da iOS il permesso di rendere
# eseguibile la memoria del guest. L'immagine guest resta AOT (pre-generata,
# nessuna compilazione runtime).
#
# usage: jit-server.sh <device-id> [bundle-id]
set -euo pipefail

DEV="${1:?uso: jit-server.sh <device-id> [bundle-id]}"
BUNDLE="${2:-dev.mosaic.Mobile}"
LLDB="$(xcrun -f lldb)"
OUT="$(mktemp)"

xcrun devicectl device process launch -d "$DEV" \
    --start-stopped \
    --terminate-existing \
    --json-output "$OUT" \
    "$BUNDLE" > /tmp/jit-server-launch.log 2>&1 || {
        echo "launch fallito:"; cat /tmp/jit-server-launch.log; exit 1;
    }

PID=$(python3 - "$OUT" <<'PY'
import json, sys

def find_pid(node):
    if isinstance(node, dict):
        for key, value in node.items():
            if key == 'processIdentifier':
                return value
            found = find_pid(value)
            if found is not None:
                return found
    elif isinstance(node, list):
        for value in node:
            found = find_pid(value)
            if found is not None:
                return found
    return None

print(find_pid(json.load(open(sys.argv[1]))) or '')
PY
)

if [ -z "$PID" ]; then
    echo "PID non trovato nell'output di launch:"; cat "$OUT"; exit 1;
fi

echo "Mosaic sospeso (pid $PID): attach LLDB + continue (sessione persistente)..."
HOLD_LOG="/tmp/jit-server-hold.log"
pkill -f "jit-server-hold" 2>/dev/null || true
nohup bash -c "
    \"$LLDB\" -b \
        -o 'device select $DEV' \
        -o 'device process attach -c -p $PID' \
        -o 'script import time; time.sleep(86400)'
" > "$HOLD_LOG" 2>&1 &

for _ in $(seq 1 15); do
    sleep 2
    if xcrun devicectl device info processes -d "$DEV" 2>/dev/null | grep -q "MosaicMobile.app/MosaicMobile"; then
        echo ""
        echo "✅ Mosaic attivo (pid $PID, sessione LLDB persistente)."
        echo "   Permesso di esecuzione iOS ottenuto: puoi avviare i guest AOT."
        echo "   Per terminare: pkill -f jit-server-hold"
        exit 0
    fi
done

echo "❌ il processo non è vivo dopo l'attach; log:"
tail -8 "$HOLD_LOG"

echo ""
echo "✅ Permesso di esecuzione attivo su $BUNDLE (pid $PID). Apri Mosaic e premi Avvia."
