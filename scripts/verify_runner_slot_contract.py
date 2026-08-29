#!/usr/bin/env python3
# Mosaic — runner-slot isolation contract verifier.
# Copyright (C) 2026 Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: validates static identities, generation-bound wiring and cold-runner policy.
# Changelog:
# - 2026-08-29 — require edge-triggered fast input and forbid periodic drain timers.
# - 2026-08-29 — require kernel liveness leases and forbid periodic runner watchdogs/heartbeats.
# - 2026-08-29 — forbid runner startup/active polling regressions.
# - 2026-08-29 — forbid permanent get-task-allow and require bounded transport keys.
# - 2026-08-29 — accept only the dedicated VFS group in addition to runner groups.
# - 2026-08-29 — verify scene-owned LRU focus and phone presenter wiring.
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
VFS_GROUP = "group.dev.mosaic.vfs"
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
    runner_groups = {f"{GROUP_PREFIX}{slot}" for slot in range(SLOT_COUNT)}
    expected_host_groups = runner_groups | {VFS_GROUP}
    host_path = root / "apps/mobile-host/MosaicMobile.entitlements"
    host = read_plist(host_path)
    host_groups = set(host.get("com.apple.security.application-groups", []))
    if host_groups != expected_host_groups:
        fail(
            f"{host_path}: host groups must be exactly {sorted(expected_host_groups)}, "
            f"got {sorted(host_groups)}"
        )
    if LEGACY_GROUP in host_groups:
        fail(f"{host_path}: legacy shared app-group is forbidden")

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
        if VFS_GROUP in groups:
            fail(f"{path}: runner slots must not receive the File Provider VFS group")
        if LEGACY_GROUP in groups:
            fail(f"{path}: legacy shared app-group is forbidden")
        if entitlements.get("get-task-allow") is True:
            fail(f"{path}: get-task-allow must not be permanently enabled on guest runners")


def verify_xcodegen(root: Path) -> None:
    path = root / "ios/MosaicAOT/project.yml"
    text = read_text(path)
    if LEGACY_GROUP in text:
        fail(f"{path}: legacy shared app-group is forbidden")
    if "get-task-allow" in text:
        fail(f"{path}: XcodeGen must not regenerate get-task-allow for runner slots")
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
    require(text, 'require_profile_group "$runner_profile"', path)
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
    require(launch_text, "WaitForEventDrivenRunnerStartup", launch)
    require(launch_text, "StartEventDrivenRunnerSupervision", launch)
    require(launch_text, "DISPATCH_SOURCE_TYPE_VNODE", launch)
    require(launch_text, '@"liveness.lock"', launch)
    require(launch_text, "flock(livenessFD, LOCK_EX)", launch)
    if "[NSThread sleepForTimeInterval:0.05]" in launch_text:
        fail(f"{launch}: 20 Hz startup polling must not be reintroduced")
    if "[NSThread sleepForTimeInterval:0.25]" in launch_text:
        fail(f"{launch}: 4 Hz active-runner polling must not be reintroduced")
    for forbidden in (
        "__block dispatch_source_t watchdog",
        "lastGrowth",
        "heartbeat assente oltre",
    ):
        if forbidden in launch_text:
            fail(f"{launch}: periodic active-runner liveness watchdog must not be reintroduced")

    input_transport = root / "apps/mobile-host/MosaicInputTransport.mm"
    input_text = read_text(input_transport)
    require(input_text, "MOSAICRunnerAppGroupForInputKey(inputKey)", input_transport)
    require(input_text, "MosaicAppendJSONEvent(appGroup, inputKey", input_transport)


def verify_fast_input_wakeup(root: Path) -> None:
    abi = root / "src/core/include/mosaic/core/InputRing.h"
    abi_text = read_text(abi)
    require(abi_text, "#define MOSAIC_INPUT_RING_VERSION 3u", abi)
    require(abi_text, "consumer_ready", abi)
    require(abi_text, "consumer_waiting", abi)
    require(abi_text, "MOSAIC_INPUT_RING_WAKE_ARMED", abi)
    require(abi_text, "MOSAIC_INPUT_RING_WAKE_POSTED", abi)
    require(abi_text, "mosaic_input_ring_prepare_consumer_sleep", abi)
    require(abi_text, "mosaic_input_ring_claim_consumer_wakeup", abi)
    require(abi_text, "mosaic_input_ring_retry_consumer_wakeup", abi)
    require(abi_text, "mosaic_input_ring_consumer_did_wake", abi)

    producer = root / "apps/mobile-host/MosaicInputTransport.mm"
    producer_text = read_text(producer)
    require(producer_text, "notify_post", producer)
    require(producer_text, "mosaic_input_ring_consumer_is_ready", producer)
    require(producer_text, "mosaic_input_ring_claim_consumer_wakeup", producer)
    require(producer_text, "mosaic_input_ring_retry_consumer_wakeup", producer)

    consumer = root / "src/compatibility/shims/ios/appkit/MosaicAppKitFastInput.inc"
    consumer_text = read_text(consumer)
    require(consumer_text, "notify_register_dispatch", consumer)
    require(consumer_text, "mosaic_input_ring_set_consumer_ready", consumer)
    require(consumer_text, "mosaic_input_ring_consumer_did_wake", consumer)
    require(consumer_text, "mosaic_input_ring_prepare_consumer_sleep", consumer)
    require(consumer_text, "MosaicFastInputScheduleDrain", consumer)
    for forbidden in (
        "NSTimer",
        "timerWithTimeInterval",
        "kMosaicFastInputActiveInterval",
        "kMosaicFastInputIdleInterval",
        "adaptive 120/30 Hz drain",
    ):
        if forbidden in consumer_text:
            fail(f"{consumer}: periodic fast-input drain must not be reintroduced")

    tests = root / "tests/unit/input_ring_test.cpp"
    tests_text = read_text(tests)
    require(tests_text, "MOSAIC_INPUT_RING_VERSION == 3u", tests)
    require(tests_text, "mosaic_input_ring_prepare_consumer_sleep", tests)
    require(tests_text, "mosaic_input_ring_claim_consumer_wakeup", tests)
    require(tests_text, "mosaic_input_ring_retry_consumer_wakeup", tests)


def verify_runner_identity(root: Path) -> None:
    identity = root / "ios/MosaicAOT/Sources/MosaicRunnerSlotIdentity.swift"
    identity_text = read_text(identity)
    require(identity_text, "static let slotCount = 4", identity)
    require(identity_text, f'static let extensionPrefix = "{EXTENSION_PREFIX}"', identity)
    require(identity_text, f'static let groupPrefix = "{GROUP_PREFIX}"', identity)
    require(identity_text, "static let maximumTransportKeyLength = 160", identity)
    require(identity_text, "key.count <= maximumTransportKeyLength", identity)
    require(identity_text, 'let prefix = "s\\(expectedSlot)-g\\(generation)-"', identity)

    handler = root / "ios/MosaicAOT/Sources/MosaicAOTRunnerHandler.swift"
    handler_text = read_text(handler)
    require(handler_text, "MosaicRunnerSlotIdentity.current()", handler)
    require(handler_text, "identity.validate(request: request)", handler)
    require(handler_text, 'setenv("MOSAIC_RUNNER_APP_GROUP", identity.appGroupIdentifier, 1)', handler)
    require(handler_text, '"runnerSlot": identity.slotIndex', handler)
    require(handler_text, '"runnerGeneration": generation', handler)
    require(handler_text, "acquireLivenessLease", handler)
    require(handler_text, 'appendingPathComponent("liveness.lock")', handler)
    require(handler_text, "flock(fd, LOCK_EX | LOCK_NB)", handler)
    require(handler_text, "O_NOFOLLOW", handler)
    require(handler_text, "_exit(0)", handler)
    require(handler_text, "_exit(1)", handler)
    for forbidden in (
        "DispatchSource.makeTimerSource",
        "[MosaicRunner] heartbeat",
        "MainThreadProbe",
    ):
        if forbidden in handler_text:
            fail(f"{handler}: periodic runner liveness wakeups must not be reintroduced")
    if LEGACY_GROUP in handler_text or VFS_GROUP in handler_text:
        fail(f"{handler}: runner must never gain legacy/VFS group routing")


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
        "MosaicScenePhoneExperienceController.mm",
    ):
        require(cmake_text, source, cmake)

    manager_header = root / "apps/mobile-host/MosaicRunnerResourceManager.h"
    manager_header_text = read_text(manager_header)
    require(manager_header_text, "ownerKey:(NSString*)ownerKey", manager_header)

    manager = root / "apps/mobile-host/MosaicRunnerResourceManager.mm"
    manager_text = read_text(manager)
    require(manager_text, "NSProcessInfo.processInfo.physicalMemory", manager)
    require(manager_text, "UIApplicationDidReceiveMemoryWarningNotification", manager)
    require(manager_text, "self.sessions.count + self.pending.count", manager)
    require(manager_text, "MOSAICRequestGuestTermination", manager)
    require(manager_text, "leastRecentlyUsedSessionLocked", manager)
    require(manager_text, "MOSAICRunnerMemoryPressureStateCritical", manager)
    require(manager_text, "focusedTokensByOwner", manager)
    require(manager_text, "pendingReservationForControllerLocked", manager)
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
    require(desktop_text, "desktop.scene.", desktop)
    require(desktop_text, "ownerKey:[self mosaicRunnerFocusOwnerKey]", desktop)

    phone = root / "apps/mobile-host/MosaicScenePhoneExperienceController.mm"
    phone_text = read_text(phone)
    require(phone_text, "phone.scene.", phone)
    require(phone_text, "pendingReplacementEntry", phone)
    require(phone_text, "requestGuestProcessTerminationWithReason", phone)
    require(phone_text, "MOSAICGuestDidTerminateNotification", phone)

    main = root / "apps/mobile-host/main.mm"
    main_text = read_text(main)
    require(main_text, "MosaicScenePhoneExperienceController", main)
    require(main_text, "MosaicSceneDesktopExperienceController", main)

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
        verify_fast_input_wakeup,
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
        "edge-triggered fast input and authoritative recycle"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
