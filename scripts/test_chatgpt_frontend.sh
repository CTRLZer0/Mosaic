#!/bin/bash
set -euo pipefail

# Mosaic — ChatGPT physical-device guest acceptance runner.
# SPDX-License-Identifier: AGPL-3.0-only
#
# Drives the strict physical-device ChatGPT acceptance path through
# test_mobile_apps.sh. A PASS requires the ChatGPT guest to launch inside an
# isolated runner slot, survive the supervision window, and produce an
# on-device screenshot of the rendered frontend.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEVICE="${MOSAIC_DEVICE:-}"
TIMEOUT="${MOSAIC_CHATGPT_TIMEOUT:-240}"
NO_BUILD=0

usage() {
    cat <<'EOF'
Usage: scripts/test_chatgpt_frontend.sh [options]

Options:
  --device UDID       CoreDevice identifier; otherwise test_mobile_apps.sh default is used
  --no-build          Reuse the already installed/built Mosaic host
  --timeout SECONDS   ChatGPT guest timeout (default: 240)

Normal path:
  scripts/test_chatgpt_frontend.sh

The Mosaic mobile-host build embeds the generated ChatGPT compatibility shims
(see tools/shimgen) before this test starts. Set MOSAIC_GUEST_APP to the local
ChatGPT.app bundle to regenerate the shim sources from a fresh audit.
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

args=(--app-id com.openai.codex --timeout "$TIMEOUT")
if [[ -n "$DEVICE" ]]; then
    args+=(--device "$DEVICE")
fi
if [[ "$NO_BUILD" == "1" ]]; then
    args+=(--no-build)
fi

exec "$ROOT/scripts/test_mobile_apps.sh" "${args[@]}"
