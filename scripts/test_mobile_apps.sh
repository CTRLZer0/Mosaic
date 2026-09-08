#!/bin/bash
set -euo pipefail

# Mosaic — device smoke-test runner.
# Copyright (C) 2026 Mosaic contributors.
# SPDX-License-Identifier: AGPL-3.0-only
# Module: repeatable CoreDevice smoke tests for imported guest applications.
# Changelog:
# - 2026-08-30 — require native QPA, window IOSurface, OpenGL viewport and screenshot for FreeCAD.
# - 2026-08-28 — terminate an existing host explicitly before injecting a run.
# - 2026-08-28 — wait for host and runner extension processes to fully exit.
#
# Installs the current host build, launches imported guests without UI taps,
# pulls the persistent run journal and captures the host window on-device.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEVICE="${MOSAIC_DEVICE:-}"
if [ -z "$DEVICE" ]; then DEVICE="$(python3 "$ROOT/scripts/resolve_mobile_device.py")"; fi
ARTIFACT_ROOT="${MOSAIC_TEST_ARTIFACTS:-/tmp/mosaic-device-tests/$(date +%Y%m%d-%H%M%S)}"
NEW_APP_SOURCE=""
RUN_ALL=1
BUILD=1
TIMEOUT=180
QT_PLATFORM=""
QT_STYLE=""
JIT_PROBE=0
JIT_RELAY="mac"
GUEST_DOCUMENT=""
REQUESTED_APPS=()

usage() {
    cat <<'EOF'
Usage: scripts/test_mobile_apps.sh [options]

Options:
  --device UDID       CoreDevice identifier (default: configured iPad)
  --app-id ID         Test only this imported bundle identifier (repeatable)
  --all               Test every imported app, FreeCAD first (default)
  --new-app PATH      Copy a new .app/.zip/.dmg to the iPad, import and run it
  --no-build          Reuse the installed host instead of rebuilding/installing
  --timeout SECONDS   Per-app result timeout (default: 180)
  --qt-platform NAME  Override Qt QPA backend for diagnostics (e.g. offscreen)
  --qt-style NAME     Override Qt widget style for diagnostics (e.g. Fusion)
  --jit-probe         Bless and execute a generated ARM64 function in the runner
  --jit-relay MODE    JIT probe transport: mac (default) or embedded StikJIT
  --document PATH     Open this Mosaic VFS path with the selected guest (e.g. /Files/App.xcodeproj)

FreeCAD is intentionally stricter than the generic GUI smoke test. A PASS for
org.freecad.FreeCAD requires the native Mosaic QPA, at least one non-zero Qt
window IOSurface, the QPA-scoped OpenGL IOSurface readback, and an on-device
screenshot. A process that merely reaches its event loop is not considered
frontend-ready.
EOF
}

while (($# > 0)); do
    case "$1" in
        --device)
            DEVICE="${2:?missing device identifier}"
            shift 2
            ;;
        --app-id)
            REQUESTED_APPS+=("${2:?missing bundle identifier}")
            RUN_ALL=0
            shift 2
            ;;
        --all)
            RUN_ALL=1
            shift
            ;;
        --new-app)
            NEW_APP_SOURCE="${2:?missing application path}"
            shift 2
            ;;
        --no-build)
            BUILD=0
            shift
            ;;
        --timeout)
            TIMEOUT="${2:?missing timeout}"
            shift 2
            ;;
        --qt-platform)
            QT_PLATFORM="${2:?missing Qt platform}"
            shift 2
            ;;
        --qt-style)
            QT_STYLE="${2:?missing Qt style}"
            shift 2
            ;;
        --jit-probe)
            JIT_PROBE=1
            shift
            ;;
        --jit-relay)
            JIT_RELAY="${2:?missing JIT relay mode}"
            shift 2
            ;;
        --document)
            GUEST_DOCUMENT="${2:?missing VFS document path}"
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

if [[ "$JIT_RELAY" != "mac" && "$JIT_RELAY" != "embedded" ]]; then
    echo "unsupported JIT relay mode: $JIT_RELAY (expected mac or embedded)" >&2
    exit 2
fi

for command_name in xcrun python3; do
    command -v "$command_name" >/dev/null || {
        echo "required command not found: $command_name" >&2
        exit 1
    }
done

mkdir -p "$ARTIFACT_ROOT"
echo "Artifacts: $ARTIFACT_ROOT"
echo "Device: $DEVICE"

copy_from_device() {
    local source="$1"
    local destination="$2"
    local operation_timeout="${3:-30}"
    local max_attempts="${4:-4}"
    mkdir -p "$(dirname "$destination")"
    # The host rotates session logs while the copy enumerates Documents/Logs,
    # which can race with CoreDevice. Bound every copy independently so a
    # single stalled transport operation can never overrun the caller's test
    # deadline by several minutes.
    local attempt
    for ((attempt = 1; attempt <= max_attempts; attempt++)); do
        if xcrun devicectl device copy from \
            --device "$DEVICE" \
            --domain-type appDataContainer \
            --domain-identifier dev.mosaic.Mobile \
            --source "$source" \
            --destination "$destination" \
            --timeout "$operation_timeout" \
            --quiet; then
            return 0
        fi
        if ((attempt < max_attempts)); then sleep 1; fi
    done
    return 1
}

copy_vfs_from_device() {
    local source="$1"
    local destination="$2"
    mkdir -p "$(dirname "$destination")"
    xcrun devicectl device copy from \
        --device "$DEVICE" \
        --domain-type appGroupDataContainer \
        --domain-identifier group.dev.mosaic.vfs \
        --source "$source" \
        --destination "$destination" \
        --timeout 300 \
        --quiet
}

pull_snapshot() {
    local destination="$1"
    mkdir -p "$destination"
    if ! copy_from_device Documents/Logs "$destination/Logs"; then
        return 1
    fi
    if ! copy_from_device Documents/Logs/sessions.plist "$destination/sessions.plist"; then
        return 1
    fi
    return 0
}

write_empty_sessions() {
    python3 - "$1" <<'PY'
import plistlib
import sys

with open(sys.argv[1], "wb") as stream:
    plistlib.dump({"sessions": [], "active": ""}, stream)
PY
}

if ! copy_vfs_from_device MosaicVFS/Applications/.library.json "$ARTIFACT_ROOT/initial-library.json"; then
    # Backward-compatible fallback for pre-shared-VFS builds.
    copy_from_device Documents/Applications/.library.json "$ARTIFACT_ROOT/initial-library.json"
fi
copy_from_device Documents/Logs/sessions.plist "$ARTIFACT_ROOT/baseline-sessions.plist" \
    || write_empty_sessions "$ARTIFACT_ROOT/baseline-sessions.plist"

IMPORTED_APP_IDS=()
while IFS= read -r identifier; do
    if [[ -n "$identifier" ]]; then
        IMPORTED_APP_IDS+=("$identifier")
    fi
done < <(python3 - "$ARTIFACT_ROOT/initial-library.json" "$RUN_ALL" "${REQUESTED_APPS[*]:-}" <<'PY'
import json
import sys

items = json.load(open(sys.argv[1], encoding="utf-8"))
all_apps = sys.argv[2] == "1"
requested = [value for value in sys.argv[3].split() if value]
if all_apps:
    identifiers = [item.get("bundleIdentifier") for item in items]
    identifiers = [value for value in identifiers if value]
    identifiers.sort(key=lambda value: (value != "org.freecad.FreeCAD", value.lower()))
else:
    identifiers = requested
known = {item.get("bundleIdentifier") for item in items}
missing = [value for value in identifiers if value not in known]
if missing:
    raise SystemExit("not imported on device: " + ", ".join(missing))
for identifier in identifiers:
    print(identifier)
PY
)

if ((${#IMPORTED_APP_IDS[@]} == 0)) && [[ -z "$NEW_APP_SOURCE" ]]; then
    echo "no imported applications found" >&2
    exit 1
fi

if [[ -n "$NEW_APP_SOURCE" && ! -e "$NEW_APP_SOURCE" ]]; then
    echo "new application does not exist: $NEW_APP_SOURCE" >&2
    exit 1
fi

if [[ "$BUILD" == "1" ]]; then
    echo "Building and installing the current host…"
    if ! MOSAIC_SKIP_DEVICE_LAUNCH=1 "$ROOT/scripts/build_mobile_host.sh" "$DEVICE" \
        >"$ARTIFACT_ROOT/build.log" 2>&1; then
        tail -120 "$ARTIFACT_ROOT/build.log" >&2
        exit 1
    fi
else
    echo "Reusing the installed host (--no-build)."
fi

launch_host() {
    local bundle_identifier="$1"
    local import_path="$2"
    local run_id="$3"
    local launch_directory="$4"
    local environment
    environment=$(python3 - "$bundle_identifier" "$import_path" "$run_id" "$QT_PLATFORM" "$QT_STYLE" "$GUEST_DOCUMENT" <<'PY'
import json
import sys

values = {"MOSAIC_AUTOTEST_RUN_ID": sys.argv[3]}
if sys.argv[1]:
    values["MOSAIC_AUTOTEST_BUNDLE_IDENTIFIER"] = sys.argv[1]
if sys.argv[2]:
    values["MOSAIC_AUTOTEST_IMPORT_PATH"] = sys.argv[2]
if sys.argv[4]:
    values["MOSAIC_AUTOTEST_QT_PLATFORM"] = sys.argv[4]
if sys.argv[5]:
    values["MOSAIC_AUTOTEST_QT_STYLE"] = sys.argv[5]
if sys.argv[6]:
    values["MOSAIC_AUTOTEST_DOCUMENT_PATH"] = sys.argv[6]
print(json.dumps(values, separators=(",", ":")))
PY
    )
    if [[ "$JIT_PROBE" == "1" ]]; then
        environment=$(python3 - "$environment" "$JIT_RELAY" <<'PY'
import json, sys
values = json.loads(sys.argv[1])
values["MOSAIC_ENABLE_APPEX_JIT_DIAGNOSTIC"] = "1"
values["MOSAIC_AUTOTEST_JIT_PROBE"] = "1"
if sys.argv[2] == "mac":
    values["MOSAIC_AUTOTEST_JIT_EXTERNAL_RELAY"] = "1"
print(json.dumps(values, separators=(",", ":")))
PY
        )
    fi
    local process_snapshot="$launch_directory/processes-before-launch.json"
    terminate_existing_mosaic_processes "$process_snapshot"
    if [[ "$JIT_PROBE" == "1" && "$JIT_RELAY" == "mac" ]]; then
        "$ROOT/scripts/jit-runner-relay.sh" "$DEVICE" 45 \
            >"$launch_directory/jit-relay.log" 2>&1 &
        echo $! >"$launch_directory/jit-relay.pid"
    fi
    xcrun devicectl device process launch \
        --device "$DEVICE" \
        --environment-variables "$environment" \
        --json-output "$launch_directory/devicectl-launch.json" \
        --log-output "$launch_directory/devicectl-launch.log" \
        dev.mosaic.Mobile
}

terminate_existing_mosaic_processes() {
    local process_snapshot="$1"
    local attempt
    for ((attempt = 0; attempt < 30; attempt++)); do
        xcrun devicectl device info processes \
            --device "$DEVICE" \
            --json-output "$process_snapshot" \
            --quiet >/dev/null 2>&1 || true
        local process_ids
        process_ids=$(python3 - "$process_snapshot" <<'PY'
import json
import sys

try:
    processes = json.load(open(sys.argv[1], encoding="utf-8"))
except (OSError, ValueError):
    processes = {}
for process in processes.get("result", {}).get("runningProcesses", []):
    executable = process.get("executable", "")
    leaf = executable.rsplit("/", 1)[-1]
    if executable.endswith("/MosaicMobile") or leaf.startswith("MosaicAOTSlot"):
        print(process.get("processIdentifier", ""))
PY
        )
        if [[ -z "$process_ids" ]]; then
            return 0
        fi
        while IFS= read -r process_id; do
            [[ -n "$process_id" ]] || continue
            xcrun devicectl device process terminate \
                --device "$DEVICE" \
                --pid "$process_id" \
                --timeout 30 \
                --quiet >/dev/null 2>&1 || true
        done <<<"$process_ids"
        sleep 0.5
    done
    echo "Mosaic host or runner did not exit before relaunch" >&2
    return 1
}

session_state() {
    local baseline_logs="$1"
    local snapshot="$2"
    local bundle_identifier="$3"
    python3 - "$baseline_logs" "$snapshot/Logs" "$bundle_identifier" <<'PY'
import json
import pathlib
import re
import sys

baseline = {path.name for path in pathlib.Path(sys.argv[1]).glob("*.log")}
target = sys.argv[3]
selected = None
selected_text = ""
current_paths = sorted(
    pathlib.Path(sys.argv[2]).glob("*.log"),
    key=lambda path: path.stat().st_mtime,
    reverse=True,
)
trusted_single_log = len(current_paths) == 1
for path in current_paths:
    if path.name in baseline:
        continue
    text = path.read_text(encoding="utf-8", errors="replace")
    if target and target not in text and not trusted_single_log:
        continue
    if not target and not trusted_single_log and \
       "[Mosaic] sessione avviata" not in text and "[Mosaic] Run #" not in text:
        continue
    selected = path
    selected_text = text
    break

if selected is None:
    print(json.dumps({"state": "pending"}))
    raise SystemExit(2)

is_freecad = target == "org.freecad.FreeCAD"
qpa_ready = "[MosaicQtQPA] Qt " in selected_text and "initialized without qcocoa" in selected_text
qt_surface_matches = re.findall(
    r"\[MosaicHost\] Qt window=\d+ surface=(\d+).*?visible=(\d+).*?alive=(\d+)",
    selected_text,
)
qt_surface_ready = any(int(surface) > 0 and visible == "1" and alive == "1"
                       for surface, visible, alive in qt_surface_matches)
opengl_ready = "[MosaicOpenGL] QPA IOSurface readback ready" in selected_text
legacy_frame_seen = "[MosaicHost] guest frame ricevuto:" in selected_text

result = {
    "state": "pending",
    "logID": selected.stem,
    "log": selected_text,
    "frontend": {
        "nativeQPA": qpa_ready,
        "qtWindowSurface": qt_surface_ready,
        "openGLWindowSurface": opengl_ready,
        "legacyGlobalFrameSeen": legacy_frame_seen,
    },
}
failure_markers = (
    "guest fatal signal:",
    "Guest crash rilevato",
    "Preparazione guest fallita",
    "Preparazione bundle guest fallita",
    "Avvio runner fallito",
    "Avvio guest fallito",
    "[MosaicRunner] runner error:",
    "Esecuzione interrotta",
)
if any(marker in selected_text for marker in failure_markers):
    result["state"] = "failed"
    result["reason"] = "guest/runtime failure marker"
    print(json.dumps(result, ensure_ascii=False))
    raise SystemExit(1)

if "[MosaicJITProbe] PASS" in selected_text:
    result["state"] = "jit-ready"
    print(json.dumps(result, ensure_ascii=False))
    raise SystemExit(0)
if "[MosaicJITProbe] FAIL" in selected_text:
    result["state"] = "failed"
    result["reason"] = "dynamic-code probe failed in runner appex"
    print(json.dumps(result, ensure_ascii=False))
    raise SystemExit(1)

if is_freecad:
    # FreeCAD is the end-to-end GUI acceptance case. Merely starting its event
    # loop is insufficient: the frontend must have escaped qcocoa, presented a
    # real Qt top-level IOSurface, and produced an OpenGL viewport IOSurface.
    missing = []
    if not qpa_ready:
        missing.append("native Mosaic QPA")
    if not qt_surface_ready:
        missing.append("visible Qt window IOSurface")
    if not opengl_ready:
        missing.append("window-scoped OpenGL IOSurface")
    if not missing:
        result["state"] = "frontend-ready"
        print(json.dumps(result, ensure_ascii=False))
        raise SystemExit(0)
    if "Guest terminato" in selected_text:
        result["state"] = "failed"
        result["reason"] = "FreeCAD exited before frontend readiness: " + ", ".join(missing)
        print(json.dumps(result, ensure_ascii=False))
        raise SystemExit(1)
    result["reason"] = "waiting for: " + ", ".join(missing)
    print(json.dumps(result, ensure_ascii=False))
    raise SystemExit(2)

if "Guest terminato" in selected_text:
    exit_code = None
    for line in selected_text.splitlines():
        if line.startswith("Exit code "):
            try:
                exit_code = int(line[len("Exit code "):].strip())
            except ValueError:
                pass
    if exit_code == 0:
        result["state"] = "passed"
        print(json.dumps(result, ensure_ascii=False))
        raise SystemExit(0)
    result["state"] = "failed"
    print(json.dumps(result, ensure_ascii=False))
    raise SystemExit(1)

# Generic GUI guests intentionally keep the runner alive and only emit this
# durable marker after their event loop is established. FreeCAD is handled by
# the stricter frontend gate above.
if "Guest avviato" in selected_text or "sessione mantenuta attiva" in selected_text:
    result["state"] = "passed"
    print(json.dumps(result, ensure_ascii=False))
    raise SystemExit(0)

print(json.dumps(result, ensure_ascii=False))
raise SystemExit(2)
PY
}

new_session_log_name() {
    local baseline_sessions="$1"
    local current_sessions="$2"
    local bundle_identifier="$3"
    python3 - "$baseline_sessions" "$current_sessions" "$bundle_identifier" <<'PYSINGLE'
import plistlib
import sys

def load(path):
    try:
        with open(path, "rb") as stream:
            value = plistlib.load(stream)
            return value if isinstance(value, dict) else {}
    except (OSError, ValueError, plistlib.InvalidFileException):
        return {}

baseline = load(sys.argv[1])
current = load(sys.argv[2])
target = sys.argv[3]
known = {
    item.get("logID") for item in baseline.get("sessions", [])
    if isinstance(item, dict) and item.get("logID")
}
for item in current.get("sessions", []):
    if not isinstance(item, dict):
        continue
    log_id = item.get("logID")
    if not log_id or log_id in known:
        continue
    if target and item.get("bundleIdentifier") != target:
        continue
    name = item.get("logFileName")
    if isinstance(name, str) and name:
        print(name)
        raise SystemExit(0)
    print(f"{log_id}.log")
    raise SystemExit(0)
raise SystemExit(2)
PYSINGLE
}

wait_for_result() {
    local run_directory="$1"
    local baseline_sessions="$2"
    local bundle_identifier="$3"
    local run_id="$4"
    local deadline=$((SECONDS + TIMEOUT))
    local attempt=0
    mkdir -p "$run_directory/baseline-logs"
    while ((SECONDS < deadline)); do
        local snapshot="$run_directory/snapshots/$attempt"
        mkdir -p "$snapshot/Logs"

        # Current builds mirror the live guest stream to a deterministic
        # automation artifact. This avoids copying the entire historical Logs
        # directory on every poll while preserving the normal user log store.
        if copy_from_device "Documents/Automation/$run_id-guest.log" "$snapshot/Logs/guest.log" 5 1; then
            if [[ -n "$bundle_identifier" ]] && ! grep -Fq "bundle=$bundle_identifier" "$snapshot/Logs/guest.log"; then
                rm -f "$snapshot/Logs/guest.log"
                attempt=$((attempt + 1))
                sleep 1
                continue
            fi
            local state
            local code
            set +e
            state=$(session_state "$run_directory/baseline-logs" "$snapshot" "$bundle_identifier")
            code=$?
            set -e
            if [[ "$code" == "0" || "$code" == "1" ]]; then
                printf '%s\n' "$state" >"$run_directory/result.json"
                printf '%s\n' "$state" | python3 -c \
                    'import json,sys; value=json.load(sys.stdin); print(value.get("state","unknown"))'
                return "$code"
            fi
        fi

        # Compatibility fallback for an older installed host that does not yet
        # emit the deterministic automation stream.
        if copy_from_device Documents/Logs/sessions.plist "$snapshot/sessions.plist" 5 1; then
            local log_name=""
            set +e
            log_name=$(new_session_log_name "$baseline_sessions" "$snapshot/sessions.plist" "$bundle_identifier")
            local name_code=$?
            set -e
            if [[ "$name_code" == "0" && -n "$log_name" ]]; then
                rm -f "$snapshot/Logs/guest.log"
                if copy_from_device "Documents/Logs/$log_name" "$snapshot/Logs/$log_name" 5 1; then
                    local fallback_state
                    local fallback_code
                    set +e
                    fallback_state=$(session_state "$run_directory/baseline-logs" "$snapshot" "$bundle_identifier")
                    fallback_code=$?
                    set -e
                    if [[ "$fallback_code" == "0" || "$fallback_code" == "1" ]]; then
                        printf '%s\n' "$fallback_state" >"$run_directory/result.json"
                        printf '%s\n' "$fallback_state" | python3 -c \
                            'import json,sys; value=json.load(sys.stdin); print(value.get("state","unknown"))'
                        return "$fallback_code"
                    fi
                fi
            fi
        fi
        attempt=$((attempt + 1))
        sleep 2
    done
    printf '%s\n' '{"state":"timeout"}' >"$run_directory/result.json"
    echo "timeout"
    return 1
}

wait_for_screenshot() {
    local run_directory="$1"
    local run_id="$2"
    local deadline=$((SECONDS + 25))
    while ((SECONDS < deadline)); do
        if copy_from_device "Documents/Automation/$run_id.png" "$run_directory/screenshot.png"; then
            file "$run_directory/screenshot.png" >"$run_directory/screenshot.info"
            return 0
        fi
        sleep 2
    done
    echo "on-device screenshot was not produced" >"$run_directory/screenshot.info"
    return 1
}

require_freecad_frontend_artifacts() {
    local run_directory="$1"
    local result_file="$run_directory/result.json"
    if [[ ! -f "$result_file" ]]; then
        return 1
    fi
    python3 - "$result_file" "$run_directory/screenshot.png" <<'PY'
import json
import pathlib
import sys

result_path = pathlib.Path(sys.argv[1])
screenshot = pathlib.Path(sys.argv[2])
result = json.loads(result_path.read_text(encoding="utf-8"))
frontend = result.get("frontend") or {}
missing = []
if result.get("state") != "frontend-ready":
    missing.append("frontend-ready runtime state")
if not frontend.get("nativeQPA"):
    missing.append("native Mosaic QPA")
if not frontend.get("qtWindowSurface"):
    missing.append("visible Qt window IOSurface")
if not frontend.get("openGLWindowSurface"):
    missing.append("window-scoped OpenGL IOSurface")
if not screenshot.is_file() or screenshot.stat().st_size < 1024:
    missing.append("on-device frontend screenshot")
if missing:
    result["state"] = "failed"
    result["reason"] = "FreeCAD frontend acceptance failed: " + ", ".join(missing)
    result_path.write_text(json.dumps(result, ensure_ascii=False) + "\n", encoding="utf-8")
    print(result["reason"], file=sys.stderr)
    raise SystemExit(1)
result["state"] = "passed"
result["frontend"]["screenshot"] = True
result_path.write_text(json.dumps(result, ensure_ascii=False) + "\n", encoding="utf-8")
PY
}

test_one_app() {
    local bundle_identifier="$1"
    local label="$2"
    local index="$3"
    local import_path="${4:-}"
    local run_id="$(date +%Y%m%d-%H%M%S)-${index}-${bundle_identifier:-new-app}"
    local run_directory="$ARTIFACT_ROOT/$index-${bundle_identifier:-new-app}"
    mkdir -p "$run_directory"
    if ! copy_from_device Documents/Logs/sessions.plist "$run_directory/baseline-sessions.plist"; then
        write_empty_sessions "$run_directory/baseline-sessions.plist"
    fi
    echo "[$index] launching $label${bundle_identifier:+ ($bundle_identifier)}"
    launch_host "$bundle_identifier" "$import_path" "$run_id" "$run_directory"
    local result_code=0
    wait_for_result "$run_directory" "$run_directory/baseline-sessions.plist" \
        "$bundle_identifier" "$run_id" || result_code=$?

    if [[ -f "$run_directory/jit-relay.pid" ]]; then
        local relay_pid
        relay_pid="$(cat "$run_directory/jit-relay.pid")"
        if ! wait "$relay_pid"; then
            echo "[$index] JIT relay failed (see $run_directory/jit-relay.log)" >&2
            result_code=1
        fi
    fi

    local screenshot_code=0
    wait_for_screenshot "$run_directory" "$run_id" || screenshot_code=$?
    if [[ "$bundle_identifier" == "org.freecad.FreeCAD" ]]; then
        if [[ "$result_code" == "0" ]]; then
            require_freecad_frontend_artifacts "$run_directory" || result_code=1
        fi
        if [[ "$screenshot_code" != "0" ]]; then
            result_code=1
        fi
    fi

    if [[ -f "$run_directory/result.json" ]]; then
        cp "$run_directory/result.json" "$ARTIFACT_ROOT/$index-result.json"
    fi
    if [[ "$result_code" == "0" ]]; then
        echo "[$index] PASS $label"
    else
        echo "[$index] FAIL $label (artifacts: $run_directory)"
    fi
    return "$result_code"
}

overall_status=0
index=1
for bundle_identifier in "${IMPORTED_APP_IDS[@]}"; do
    label=$(python3 - "$ARTIFACT_ROOT/initial-library.json" "$bundle_identifier" <<'PY'
import json
import sys

for item in json.load(open(sys.argv[1], encoding="utf-8")):
    if item.get("bundleIdentifier") == sys.argv[2]:
        print(item.get("name") or sys.argv[2])
        break
else:
    print(sys.argv[2])
PY
    )
    test_one_app "$bundle_identifier" "$label" "$index" || overall_status=1
    index=$((index + 1))
    copy_from_device Documents/Logs/sessions.plist "$ARTIFACT_ROOT/baseline-sessions.plist" \
        || true
done

if [[ -n "$NEW_APP_SOURCE" ]]; then
    new_name="$(basename "$NEW_APP_SOURCE")"
    remote_name="${index}-$(date +%Y%m%d-%H%M%S)-$new_name"
    remote_path="Documents/MosaicAutomationInbox/$remote_name"
    echo "Copying new application to the device: $NEW_APP_SOURCE"
    xcrun devicectl device copy to \
        --device "$DEVICE" \
        --domain-type appDataContainer \
        --domain-identifier dev.mosaic.Mobile \
        --source "$NEW_APP_SOURCE" \
        --destination "$remote_path" \
        --timeout 300
    test_one_app "" "$new_name" "$index" "MosaicAutomationInbox/$remote_name" \
        || overall_status=1
fi

python3 - "$ARTIFACT_ROOT" <<'PY'
import json
import pathlib
import sys

root = pathlib.Path(sys.argv[1])
results = []
for path in sorted(root.glob("*-result.json")):
    try:
        value = json.loads(path.read_text())
    except (OSError, json.JSONDecodeError):
        continue
    results.append({"file": path.name, **value})
(root / "summary.json").write_text(json.dumps(results, indent=2, ensure_ascii=False) + "\n")
print(json.dumps(results, indent=2, ensure_ascii=False))
PY

exit "$overall_status"
