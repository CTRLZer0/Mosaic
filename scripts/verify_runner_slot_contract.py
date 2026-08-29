#!/usr/bin/env python3
# Mosaic — runner-slot isolation contract verifier.
# Copyright (C) 2026 Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: validates static identities, generation-bound wiring and cold-runner policy.
# Changelog:
# - 2026-08-29 — verify adaptive cold-runner admission and exact termination controls.
# - 2026-08-29 — initial platform-neutral isolation regression verifier.

from __future__ import annotations

import argparse
import plistlib
from pathlib import Path
import sys

SLOT_COUNT = 4
EXTENSION_PREFIX = "dev.mosaic.Mobile.MosaicAOT.Slot"
GROUP_PREFIX = "group.dev.mosaic.runner.slot"
LEGACY_GROUP = "group.dev.mosaic.shared"


def fail(message: str) -> None:
    raise RuntimeError(message)


def read_text(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8")
    except OSError as exc:
        fail(f"cannot read {path}: {exc}")


def read_plist(path: Path) -> dict:
    try:
        with path.open("rb") as handle:
            value = plistlib.load(handle)
    except (OSError, plistlib.InvalidFileException) as exc:
        fail(f"cannot parse {path}: {exc}")
    if not isinstance(value, dict):
        fail(f"{path} is not a plist dictionary")
    return value


def require(text: str, needle: str, owner: Path) -> None:
    if needle not in text:
        fail(f"{owner}: missing required contract fragment: {needle}")


def verify_entitlements(root: Path) -> None:
    expected_groups = {f"{GROUP_PREFIX}{slot}" for slot in range(SLOT_COUNT)}
    host_path = root / "apps/mobile-host/MosaicMobile.entitlements"
    host = read_plist(host_path)
    host_groups = set(host.get("com.apple.security.application-groups", []))
    if host_groups != expected_groups:
        fail(
            f"{host_path}: host groups must be exactly {sorted(expected_groups)}, "
            f"got {sorted(host_groups)}"
        )

    for slot in range(SLOT_COUNT):
        path = root / f"ios/MosaicAOT/MosaicAOTSlot{slot}.entitlements"
        entitlements = read_plist(path)
        expected_id = f"LR6H5GZD2U.{EXTENSION_PREFIX}{slot}"
        actual_id = entitlements.get("application-identifier")
        if actual_id != expected_id:
            fail(f"{path}: application-identifier {actual_id!r} != {expected_id!r}")
        groups = entitlements.get("com.apple.security.application-groups", [])
        expected_group = f"{GROUP_PREFIX}{slot}"
        if groups != [expected_group]:
            fail(f"{path}: slot must expose only {expected_group!r}, got {groups!r}")
        if LEGACY_GROUP in groups:
            fail(f"{path}: legacy shared app-group is forbidden")


def verify_xcodegen(root: Path) -> None:
    path = root / "ios/MosaicAOT/project.yml"
    text = read_text(path)
    if LEGACY_GROUP in text:
        fail(f"{path}: legacy shared app-group is forbidden")
    if "\n  MosaicAOT:\n" in text:
        fail(f"{path}: legacy single-runner target must not be packaged")

    for slot in range(SLOT_COUNT):
        require(text, f"  MosaicAOTSlot{slot}:\n", path)
        require(text, f"PRODUCT_BUNDLE_IDENTIFIER: {EXTENSION_PREFIX}{slot}", path)
        require(text, f"path: MosaicAOTSlot{slot}.entitlements", path)
        require(text, f"- {GROUP_PREFIX}{slot}", path)


def verify_build_packaging(root: Path) -> None:
    path = root / "scripts/build_mobile_host.sh"
    text = read_text(path)
    require(text, "RUNNER_SLOTS=(0 1 2 3)", path)
    require(text, 'MosaicAOTSlot${slot}', path)
    require(text, 'ios/MosaicAOT/MosaicAOTSlot${slot}.entitlements', path)
    require(text, 'codesign --verify --deep --strict', path)
    if 'cp -R "$APPEX_OUT" "$OUT_APP/PlugIns/MosaicAOT.appex"' in text:
        fail(f"{path}: legacy MosaicAOT.appex packaging path is forbidden")


def verify_host_transport(root: Path) -> None:
    transport = root / "apps/mobile-host/MosaicRunnerTransport.mm"
    transport_text = read_text(transport)
    require(transport_text, "kMosaicRunnerSlotCount = 4", transport)
    require(transport_text, 'return [NSString stringWithFormat:@"group.dev.mosaic.runner.slot%lu"', transport)
    require(transport_text, 'return [NSString stringWithFormat:@"s%lu-g%llu-%@"', transport)

    launch = root / "apps/mobile-host/MosaicLaunch.mm"
    launch_text = read_text(launch)
    require(launch_text, "acquireLeaseForAppKey", launch)
    require(launch_text, "MOSAICRunnerTransportKey(lease.slotIndex, lease.generation)", launch)
    require(launch_text, '@"runnerSlot" : @(lease.slotIndex)', launch)
    require(launch_text, '@"runnerGeneration" : @(lease.generation)', launch)
    require(launch_text, "QuarantineRunnerLease", launch)
    require(launch_text, "RecycleRunnerLease", launch)

    input_transport = root / "apps/mobile-host/MosaicInputTransport.mm"
    input_text = read_text(input_transport)
    require(input_text, "MOSAICRunnerAppGroupForInputKey(inputKey)", input_transport)
    require(input_text, "MosaicAppendJSONEvent(appGroup, inputKey", input_transport)


def verify_runner_identity(root: Path) -> None:
    identity = root / "ios/MosaicAOT/Sources/MosaicRunnerSlotIdentity.swift"
    identity_text = read_text(identity)
    require(identity_text, "static let slotCount = 4", identity)
    require(identity_text, f'static let extensionPrefix = "{EXTENSION_PREFIX}"', identity)
    require(identity_text, f'static let groupPrefix = "{GROUP_PREFIX}"', identity)
    require(identity_text, 'let prefix = "s\\(expectedSlot)-g\\(generation)-"', identity)

    handler = root / "ios/MosaicAOT/Sources/MosaicAOTRunnerHandler.swift"
    handler_text = read_text(handler)
    require(handler_text, "MosaicRunnerSlotIdentity.current()", handler)
    require(handler_text, "identity.validate(request: request)", handler)
    require(handler_text, 'setenv("MOSAIC_RUNNER_APP_GROUP", identity.appGroupIdentifier, 1)', handler)
    require(handler_text, '"runnerSlot": identity.slotIndex', handler)
    require(handler_text, '"runnerGeneration": generation', handler)
    require(handler_text, "_exit(0)", handler)
    require(handler_text, "_exit(1)", handler)
    if LEGACY_GROUP in handler_text:
        fail(f"{handler}: runner must never fall back to the legacy shared group")


def verify_desktop_gate(root: Path) -> None:
    path = root / "apps/mobile-host/MosaicDesktopGuestLaunchCoordinator.mm"
    text = read_text(path)
    require(text, "isStrictSlotPackagingAvailable", path)
    require(text, "reserveGuestForAppKey", path)
    if "return NO;" in text[text.find("- (BOOL)supportsConcurrentIsolatedGuests"):text.find("- (void)prepareControllerForEntry")]:
        fail(f"{path}: concurrent capability must not be hard-coded off")


def verify_cold_resource_management(root: Path) -> None:
    cmake = root / "apps/mobile-host/CMakeLists.txt"
    cmake_text = read_text(cmake)
    for source in (
        "MosaicRunnerControl.mm",
        "MosaicRunnerResourceManager.mm",
        "MosaicGuestConsoleController+Lifecycle.mm",
        "MosaicDesktopController+GuestLifecycle.mm",
        "MosaicPhoneController+GuestLifecycle.mm",
    ):
        require(cmake_text, source, cmake)

    manager = root / "apps/mobile-host/MosaicRunnerResourceManager.mm"
    manager_text = read_text(manager)
    require(manager_text, "NSProcessInfo.processInfo.physicalMemory", manager)
    require(manager_text, "UIApplicationDidReceiveMemoryWarningNotification", manager)
    require(manager_text, "self.sessions.count + self.pending.count", manager)
    require(manager_text, "MOSAICRequestGuestTermination", manager)
    require(manager_text, "leastRecentlyUsedSessionLocked", manager)
    require(manager_text, "MOSAICRunnerMemoryPressureStateCritical", manager)
    if "prewarm" in manager_text.lower() or "keepwarm" in manager_text.lower():
        fail(f"{manager}: default resource manager must not create a warm-pool dependency")

    control = root / "apps/mobile-host/MosaicRunnerControl.mm"
    control_text = read_text(control)
    require(control_text, "MOSAICRunnerTransportKeyParse(inputKey", control)
    require(control_text, 'openat(requestFD, "terminate.request"', control)
    require(control_text, "O_NOFOLLOW", control)

    monitor = root / "src/compatibility/shims/ios/appkit/MosaicRunnerTerminationMonitor.m"
    monitor_text = read_text(monitor)
    require(monitor_text, "MOSAIC_RUNNER_GENERATION", monitor)
    require(monitor_text, 'group.dev.mosaic.runner.slot%llu', monitor)
    require(monitor_text, '@"runnerGeneration" : @(generation)', monitor)
    require(monitor_text, '@"state" : @"terminated"', monitor)
    require(monitor_text, "_exit(0)", monitor)
    require(monitor_text, "MosaicRunnerTerminationBootstrapTimer", monitor)

    appkit_input = root / "src/compatibility/shims/ios/appkit/MosaicAppKitInput.m"
    require(read_text(appkit_input), '#import "MosaicRunnerTerminationMonitor.m"', appkit_input)

    desktop = root / "apps/mobile-host/MosaicSceneDesktopExperienceController.mm"
    desktop_text = read_text(desktop)
    require(desktop_text, "requestGuestProcessTerminationWithReason", desktop)
    require(desktop_text, "mosaicRemoveTerminalGuestForEntryID", desktop)

    perf = root / "apps/mobile-host/MosaicPerformanceCenterController.mm"
    perf_text = read_text(perf)
    require(perf_text, "MOSAICRunnerResourceStateDidChangeNotification", perf)
    require(perf_text, "sessionSnapshots", perf)
    require(perf_text, '@"Runner cold"', perf)


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify Mosaic runner-slot isolation contracts.")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    root = args.root.resolve()

    checks = (
        verify_entitlements,
        verify_xcodegen,
        verify_build_packaging,
        verify_host_transport,
        verify_runner_identity,
        verify_desktop_gate,
        verify_cold_resource_management,
    )
    try:
        for check in checks:
            check(root)
    except RuntimeError as exc:
        print(f"runner-slot contract: FAIL: {exc}", file=sys.stderr)
        return 1

    print(
        "runner-slot contract: OK — 4 cold isolated identities, generation-bound transport, "
        "adaptive admission and authoritative recycle"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
