#!/usr/bin/env python3
"""Static contract checks for the opt-in iOS 26 terminal process experiment."""

from __future__ import annotations

from pathlib import Path
import plistlib
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


def main() -> int:
    root_cmake = read("CMakeLists.txt")
    mobile_cmake = read("apps/mobile-host/CMakeLists.txt")
    host_bridge = read("apps/mobile-host/MosaicTerminalExtensionProcessBridge.swift")
    extension = read("ios/MosaicTerminalProcess/Sources/MosaicTerminalProcessExtension.swift")
    project = read("ios/MosaicTerminalProcess/project.yml")
    build = read("scripts/build_terminal_extension_process_experiment.sh")
    builtins = read("src/process/src/CommandBuiltinsSystem.cpp")
    support = read("src/process/src/CommandRuntimeSupport.cpp")

    subprocess.run(["bash", "-n", str(ROOT / "scripts/build_terminal_extension_process_experiment.sh")],
                   check=True)

    require("MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS" in root_cmake,
            "root build flag is missing")
    require("option(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS" in root_cmake,
            "experiment is not an opt-in CMake option")
    require("enable_language(Swift)" in mobile_cmake,
            "experimental mobile host does not enable Swift")
    require("XCODE_ATTRIBUTE_EX_ENABLE_EXTENSION_POINT_GENERATION YES" in mobile_cmake,
            "host extension-point generation is disabled")
    require("ExtensionFoundation REQUIRED" in mobile_cmake,
            "host is not linked against ExtensionFoundation when enabled")

    point_name = "MosaicTerminalProcess"
    bundle_id = "dev.mosaic.Mobile.TerminalProcess"
    require(f'Name("{point_name}")' in host_bridge,
            "host extension-point name changed")
    require(bundle_id in host_bridge, "host expected bundle identifier changed")
    require(f'name: "{point_name}"' in extension,
            "extension binding name does not match host definition")
    require(f'host: "dev.mosaic.Mobile"' in extension,
            "extension binding host identifier changed")
    require("AppExtensionProcess(configuration:" in host_bridge,
            "host bridge no longer exercises AppExtensionProcess")
    require("makeXPCConnection()" in host_bridge,
            "host bridge no longer measures Foundation XPC")
    require("ConnectionHandler(onConnection:" in extension,
            "extension no longer accepts host XPC connections")
    require("getpid()" in extension, "ping response no longer proves process identity")

    require("type: extensionkit-extension" in project,
            "experiment target is not an ExtensionFoundation/ExtensionKit extension")
    require('iOS: "26.0"' in project and 'deploymentTarget: "26.0"' in project,
            "experiment must remain iOS 26-only")
    require(bundle_id in project, "extension project bundle identifier changed")
    require("EX_ENABLE_EXTENSION_POINT_GENERATION: YES" in project,
            "extension binding metadata generation is disabled")

    with (ROOT / "ios/MosaicTerminalProcess/MosaicTerminalProcess.entitlements").open("rb") as handle:
        entitlements = plistlib.load(handle)
    groups = entitlements.get("com.apple.security.application-groups", [])
    require("group.dev.mosaic.vfs" in groups,
            "experimental process cannot reach Mosaic shared VFS")

    require("SDK_MAJOR" in build and '"$SDK_MAJOR" -lt 26' in build,
            "experiment packaging does not fail closed on pre-iOS-26 SDKs")
    require("MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS=ON" in build,
            "experiment packaging does not enable the host bridge")
    require("MosaicTerminalProcess.appex" in build,
            "experiment packaging does not embed the new extension")
    require("LegacyProcessProbe.app" in build,
            "legacy end-to-end comparison guest is missing")
    require("codesign --verify --deep --strict" in build,
            "experiment packaging does not verify the final nested signature")

    require("mosaic-procbench" in builtins and "mosaic-procbench" in support,
            "terminal benchmark command is not registered")
    require("MOSAICExperimentalExtensionProcessBenchmark" in builtins,
            "benchmark command is not connected to AppExtensionProcess bridge")
    require("MOSAICExperimentalLegacyRunnerBenchmark" in builtins,
            "benchmark command lost legacy runner comparison")
    require("weak_import" in builtins,
            "process core is hard-linked to the experimental mobile backend")

    # Guard against accidentally turning the experiment into a default backend.
    require(not re.search(r"set\(MOSAIC_ENABLE_EXPERIMENTAL_EXTENSION_PROCESS\s+ON", root_cmake),
            "experiment must not be enabled by default")

    print("terminal ExtensionFoundation experiment contract: OK")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, subprocess.CalledProcessError) as exc:
        print(f"terminal ExtensionFoundation experiment contract: {exc}", file=sys.stderr)
        raise SystemExit(1)
