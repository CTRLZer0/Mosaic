#!/usr/bin/env bash
# Mosaic — diagnose in-process CLI exit on macOS and the iOS Simulator.
# Copyright (C) 2026 Mosaic contributors.
# SPDX-License-Identifier: AGPL-3.0-only
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="${MOSAIC_EMBEDDED_EXIT_TEST_DIR:-$ROOT/.build/embedded-exit-test}"
SIM_UDID="${MOSAIC_SIMULATOR_UDID:-9139573C-200C-4743-AE5B-096924F405E7}"
IOS_MIN="${MOSAIC_IOS_SIM_MIN:-17.0}"

mkdir -p "$OUT/macos" "$OUT/iphonesimulator"
cd "$ROOT"

compile_platform() {
  local dest="$1"
  local sdk="$2"
  local triple_flags="$3"
  local sysroot
  sysroot="$(xcrun --sdk "$sdk" --show-sdk-path)"
  # shellcheck disable=SC2086
  xcrun --sdk "$sdk" clang -dynamiclib \
    $triple_flags \
    -isysroot "$sysroot" \
    -o "$dest/libvictim.dylib" \
    tests/embedded-exit/victim.c
  # shellcheck disable=SC2086
  xcrun --sdk "$sdk" clang -dynamiclib \
    $triple_flags \
    -isysroot "$sysroot" \
    -Wl,-no_fixup_chains \
    -o "$dest/libvictim-classic.dylib" \
    tests/embedded-exit/victim.c
  # shellcheck disable=SC2086
  xcrun --sdk "$sdk" clang \
    $triple_flags \
    -isysroot "$sysroot" \
    -I apps/mobile-host/include/runtime/runner \
    -Wl,-exported_symbol,_mosaic_embedded_exit_install \
    -Wl,-exported_symbol,_mosaic_embedded_exit_run \
    -o "$dest/host" \
    apps/mobile-host/src/runtime/runner/MosaicEmbeddedExit.c \
    tests/embedded-exit/host.c
}

echo "== Compilo harness macOS =="
compile_platform "$OUT/macos" macosx "-arch arm64 -mmacosx-version-min=14.0"

echo "== Compilo harness iOS Simulator =="
compile_platform "$OUT/iphonesimulator" iphonesimulator \
  "-arch arm64 -mios-simulator-version-min=${IOS_MIN}"

run_case() {
  local runner="$1"
  local dest="$2"
  local victim="$3"
  local scenario="$4"
  local expect_alive="$5"
  local out rc
  out="$("$runner" "$dest" "$victim" "$scenario" 2>&1)"
  rc=$?
  printf '%s\n' "$out"
  if grep -q "HOST finish .* ALIVE" <<<"$out"; then
    if [ "$expect_alive" = "1" ]; then
      echo "OK: host vivo (rc=$rc)"
      return 0
    fi
    echo "FAIL: host vivo ma doveva morire"
    return 1
  fi
  if [ "$expect_alive" = "0" ]; then
    echo "OK: processo morto rc=$rc (riproduzione del crash Mosaic)"
    return 0
  fi
  echo "FAIL: host morto rc=$rc"
  return 1
}

run_macos() {
  local dest="$1"
  local victim="$2"
  local scenario="$3"
  env MOSAIC_VICTIM_DYLIB="$dest/$victim" \
      MOSAIC_COMMAND_FAULT_LOG="$dest/command-fault.log" \
      "$dest/host" "$scenario"
}

run_sim() {
  local dest="$1"
  local victim="$2"
  local scenario="$3"
  SIMCTL_CHILD_MOSAIC_VICTIM_DYLIB="$dest/$victim" \
  SIMCTL_CHILD_MOSAIC_COMMAND_FAULT_LOG="$dest/command-fault.log" \
    xcrun simctl spawn "$SIM_UDID" "$dest/host" "$scenario"
}

run_matrix() {
  local label="$1"
  local dest="$2"
  local runner="$3"
  local failed=0
  echo
  echo "======== $label ========"

  echo
  echo "-- chained dylib, SENZA guardia: exit() --"
  run_case "$runner" "$dest" libvictim.dylib dylib-unguarded-exit 0 || failed=1

  echo
  echo "-- chained dylib, CON guardia: exit() --"
  run_case "$runner" "$dest" libvictim.dylib dylib-guarded-exit 1 || failed=1

  echo
  echo "-- chained dylib, CON guardia: _exit()  [caso iOS reale] --"
  run_case "$runner" "$dest" libvictim.dylib dylib-guarded-underline-exit 1 || failed=1

  echo
  echo "-- chained dylib, CON guardia: abort()/SIGSEGV --"
  run_case "$runner" "$dest" libvictim.dylib dylib-guarded-abort 1 || failed=1
  run_case "$runner" "$dest" libvictim.dylib dylib-guarded-segv 1 || failed=1

  echo
  echo "-- chained dylib, CON guardia: main() come awk --"
  run_case "$runner" "$dest" libvictim.dylib dylib-guarded-main 1 || failed=1

  echo
  echo "-- classic lazy-bind dylib (-no_fixup_chains), CON guardia: _exit() --"
  run_case "$runner" "$dest" libvictim-classic.dylib dylib-guarded-underline-exit 1 || failed=1

  echo
  echo "-- same-image CON guardia: exit() --"
  run_case "$runner" "$dest" libvictim.dylib same-image-guarded-exit 1 || failed=1

  return "$failed"
}

set +e
run_matrix "macOS arm64" "$OUT/macos" run_macos
macos_failed=$?

echo
echo "== Avvio iPad Pro 11-inch (M5) Simulator $SIM_UDID =="
xcrun simctl boot "$SIM_UDID" >/dev/null 2>&1
boot_rc=$?
xcrun simctl bootstatus "$SIM_UDID" -b
run_matrix "iOS Simulator iPad Pro 11-inch (M5)" "$OUT/iphonesimulator" run_sim
sim_failed=$?
set -e

echo
echo "======== riepilogo ========"
echo "macOS failed=$macos_failed  simulator failed=$sim_failed"
if [ "$macos_failed" -ne 0 ] || [ "$sim_failed" -ne 0 ]; then
  exit 1
fi
