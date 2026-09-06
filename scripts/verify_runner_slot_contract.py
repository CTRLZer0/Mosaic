#!/usr/bin/env python3
# Mosaic — runner-slot isolation contract verifier.
# Copyright (C) 2026 Mosaic contributors.
# License: GNU Affero General Public License v3.0
# SPDX-License-Identifier: AGPL-3.0-only
# Module: validates static identities, generation-bound wiring and cold-runner policy.
# Changelog:
# - 2026-08-29 — verify bounded guest argv propagation and forbid generic no-sandbox flags.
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
    host_path = root / "apps/mobile-host/config/MosaicMobile.entitlements"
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
        expected_id = f"$(DEVELOPMENT_TEAM).{EXTENSION_PREFIX}{slot}"
        actual_id = entitlements.get("application-identifier")
        if actual_id != expected_id:
            fail(f"{path}: application-identifier {actual_id!r} != {expected_id!r}")
        groups = entitlements.get("com.apple.security.application-groups", [])
        expected_groups = [f"{GROUP_PREFIX}{slot}", VFS_GROUP]
        if groups != expected_groups:
            fail(f"{path}: slot must expose {expected_groups!r}, got {groups!r}")
        if LEGACY_GROUP in groups:
            fail(f"{path}: legacy shared app-group is forbidden")
        if entitlements.get("get-task-allow") is not True:
            fail(f"{path}: get-task-allow is required for file-backed AOT mappings")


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
        require(text, "get-task-allow: true", path)
        require(text, f"- {GROUP_PREFIX}{slot}", path)
        require(text, f"- {VFS_GROUP}", path)


def verify_build_packaging(root: Path) -> None:
    path = root / "scripts/build_mobile_host.sh"
    text = read_text(path)
    require(text, "RUNNER_SLOTS=(0 1 2 3)", path)
    require(text, 'MosaicAOTSlot${slot}', path)
    require(text, 'ios/MosaicAOT/MosaicAOTSlot${slot}.entitlements', path)
    require(text, 'require_profile_group "$runner_profile"', path)
    require(text, 'require_profile_get_task_allow "$runner_profile"', path)
    require(text, 'codesign --verify --deep --strict', path)
    if "MosaicAOT.appex" in text:
        fail(f"{path}: legacy MosaicAOT.appex packaging path is forbidden")


def verify_host_transport(root: Path) -> None:
    transport = root / "apps/mobile-host/src/runtime/runner/MosaicRunnerTransport.mm"
    transport_text = read_text(transport)
    require(transport_text, "kMosaicRunnerSlotCount = 4", transport)
    require(transport_text, 'return [NSString stringWithFormat:@"group.dev.mosaic.runner.slot%lu"', transport)
    require(transport_text, 'return [NSString stringWithFormat:@"s%lu-g%llu-%@"', transport)

    launch = root / "apps/mobile-host/src/runtime/launch/MosaicLaunch.mm"
    launch_text = read_text(launch)
    require(launch_text, "acquireLeaseForAppKey", launch)
    require(launch_text, "MOSAICValidateGuestArguments(arguments, &error)", launch)
    require(launch_text, "validatedArguments,\n        startedAt", launch)

    execution = root / "apps/mobile-host/src/runtime/runner/MosaicRunnerExecution.mm"
    execution_text = read_text(execution)
    require(execution_text, "MOSAICRunnerTransportKey(lease.slotIndex, lease.generation)", execution)
    require(execution_text, '@"runnerSlot" : @(lease.slotIndex)', execution)
    require(execution_text, '@"runnerGeneration" : @(lease.generation)', execution)
    require(execution_text, '@"guestArguments" : guestArguments ?: @[]', execution)
    require(execution_text, "MOSAICLaunchPreparedGuestInRunner(", execution)
    require(execution_text, "QuarantineRunnerLease", execution)
    require(execution_text, "RecycleRunnerLease", execution)

    validation = root / "apps/mobile-host/src/runtime/launch/MosaicLaunchValidation.mm"
    validation_text = read_text(validation)
    require(validation_text, "kMaxGuestArgumentCount = 256", validation)
    require(validation_text, "kMaxGuestArgumentBytes = 128 * 1024", validation)

    input_transport = root / "apps/mobile-host/src/runtime/input/MosaicInputTransport.mm"
    input_text = read_text(input_transport)
    require(input_text, "MOSAICRunnerAppGroupForInputKey(inputKey)", input_transport)
    require(input_text, "MosaicAppendJSONEvent(appGroup, inputKey", input_transport)
    if LEGACY_GROUP in input_text or "MOSAICSendGuestInputEventLegacy" in input_text:
        fail(f"{input_transport}: legacy shared input transport is forbidden")

    coordinator = root / "apps/mobile-host/src/runtime/runner/MosaicRunnerSlotCoordinator.mm"
    coordinator_text = read_text(coordinator)
    if LEGACY_GROUP in coordinator_text or "dev.mosaic.Mobile.MosaicAOT\"" in coordinator_text:
        fail(f"{coordinator}: legacy single-runner fallback is forbidden")

    signer = root / "apps/mobile-host/src/packaging/signing/MosaicSigner.mm"
    signer_text = read_text(signer)
    if LEGACY_GROUP in signer_text or "MosaicAOT.appex" in signer_text:
        fail(f"{signer}: signer must resolve the requested packaged slot only")


def verify_runner_identity(root: Path) -> None:
    identity = root / "ios/MosaicAOT/Sources/MosaicRunnerSlotIdentity.swift"
    identity_text = read_text(identity)
    require(identity_text, "static let slotCount = 4", identity)
    require(identity_text, f'static let extensionPrefix = "{EXTENSION_PREFIX}"', identity)
    require(identity_text, f'static let groupPrefix = "{GROUP_PREFIX}"', identity)
    require(identity_text, 'let prefix = "s\\(expectedSlot)-g\\(generation)-"', identity)
    if LEGACY_GROUP in identity_text or "legacyExtensionIdentifier" in identity_text:
        fail(f"{identity}: legacy runner identity is forbidden")

    handler = root / "ios/MosaicAOT/Sources/MosaicAOTRunnerHandler.swift"
    handler_text = read_text(handler)
    require(handler_text, "MosaicRunnerSlotIdentity.current()", handler)
    require(handler_text, "identity.validate(request: request)", handler)
    require(handler_text, "validatedGuestArguments(request: request)", handler)
    require(handler_text, 'request["guestArguments"]', handler)
    require(handler_text, "mosaicMaxGuestArgumentCount = 256", handler)
    require(handler_text, "mosaicMaxGuestArgumentBytes = 128 * 1024", handler)
    require(handler_text, "let argumentStrings = [executableURL.path] + guestArguments", handler)
    require(handler_text, "let argc = Int32(argumentStrings.count)", handler)
    require(handler_text, "mosaicGuestRunOnLargeStack(entry, argc, buffer.baseAddress, environ)", handler)
    require(handler_text, 'setenv("MOSAIC_RUNNER_APP_GROUP", identity.appGroupIdentifier, 1)', handler)
    require(handler_text, '"runnerSlot": identity.slotIndex', handler)
    require(handler_text, '"runnerGeneration": generation', handler)
    require(handler_text, "_exit(0)", handler)
    require(handler_text, "_exit(1)", handler)
    if "--no-sandbox" in handler_text or "diagnosticFlags" in handler_text:
        fail(f"{handler}: generic Chromium/no-sandbox argv injection is forbidden")
    if "entry(1, buffer.baseAddress, environ)" in handler_text:
        fail(f"{handler}: guest argc must reflect the validated argv vector")
    if LEGACY_GROUP in handler_text:
        fail(f"{handler}: runner must never gain legacy shared-group routing")


def verify_desktop_gate(root: Path) -> None:
    path = root / "apps/mobile-host/src/ui/desktop/launch/MosaicDesktopGuestLaunchCoordinator.mm"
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

    manager_header = root / "apps/mobile-host/include/runtime/runner/MosaicRunnerResourceManager.h"
    manager_header_text = read_text(manager_header)
    require(manager_header_text, "ownerKey:(NSString*)ownerKey", manager_header)

    manager = root / "apps/mobile-host/src/runtime/runner/MosaicRunnerResourceManager.mm"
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

    control = root / "apps/mobile-host/src/runtime/runner/MosaicRunnerControl.mm"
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
    require(monitor_text, "mosaic_appkit_runner_set_extension_context", monitor)
    require(monitor_text, "completeRequestReturningItems:nil completionHandler:nil", monitor)

    runner_handler = root / "ios/MosaicAOT/Sources/MosaicAOTRunnerHandler.swift"
    runner_handler_text = read_text(runner_handler)
    require(runner_handler_text, "registerTerminationContext(context)", runner_handler)
    require(runner_handler_text, "mosaicGuestRegisterTerminationContext(opaque)", runner_handler)

    appkit_input = root / "src/compatibility/shims/ios/appkit/MosaicAppKitInput.m"
    require(read_text(appkit_input), '#import "MosaicRunnerTerminationMonitor.m"', appkit_input)

    desktop = root / "apps/mobile-host/src/ui/desktop/scene/MosaicSceneDesktopExperienceController.mm"
    desktop_text = read_text(desktop)
    require(desktop_text, "requestGuestProcessTerminationWithReason", desktop)
    require(desktop_text, "mosaicRemoveTerminalGuestForEntryID", desktop)
    require(desktop_text, "desktop.scene.", desktop)
    require(desktop_text, "ownerKey:[self mosaicRunnerFocusOwnerKey]", desktop)

    phone = root / "apps/mobile-host/src/ui/phone/scene/MosaicScenePhoneExperienceController.mm"
    phone_text = read_text(phone)
    require(phone_text, "phone.scene.", phone)
    require(phone_text, "pendingReplacementEntry", phone)
    require(phone_text, "requestGuestProcessTerminationWithReason", phone)
    require(phone_text, "MOSAICGuestDidTerminateNotification", phone)

    main = root / "apps/mobile-host/src/app/bootstrap/main.mm"
    main_text = read_text(main)
    require(main_text, "MosaicScenePhoneExperienceController", main)
    require(main_text, "MosaicSceneDesktopExperienceController", main)

    perf = root / "apps/mobile-host/src/diagnostics/performance/MosaicPerformanceCenterController.mm"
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
        "bounded argv, scene-aware adaptive admission and authoritative recycle"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
