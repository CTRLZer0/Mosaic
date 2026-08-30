#!/usr/bin/env python3
"""Static contract checks for Mosaic's signed-app runtime bootstrap baseline."""

from __future__ import annotations

from pathlib import Path
import plistlib
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def read(relative: str) -> str:
    return (ROOT / relative).read_text(encoding="utf-8")


def main() -> int:
    build = read("scripts/build_mobile_host.sh")
    bundle_builder = read("scripts/build_bundled_bootstrap_runtimes.sh")
    terminal = read("apps/mobile-host/MosaicSystemTerminalController.mm")
    launcher = read("apps/mobile-host/MosaicRunnerExecutableLauncher.mm")
    manager = read("apps/mobile-host/MosaicToolchainManager.h")
    runtime_header = read("apps/mobile-host/MosaicRuntimeUpdateService.h")
    cmake = read("apps/mobile-host/CMakeLists.txt")
    shell = read("src/process/src/CommandBuiltinsShell.cpp")
    path_runtime = read("src/process/src/CommandPath.cpp")

    for script in (
        "scripts/build_mobile_host.sh",
        "scripts/build_bundled_bootstrap_runtimes.sh",
        "scripts/build_curl_runtime_ios.sh",
        "scripts/build_posix_tools_runtime_mosaic.sh",
        "scripts/build_posix_shell_runtime_ios.sh",
    ):
        subprocess.run(["bash", "-n", str(ROOT / script)], check=True)

    require("build_bundled_bootstrap_runtimes.sh" in build,
            "mobile packaging does not build the local bootstrap baseline")
    require("Mosaic/BootstrapRuntimes" in build,
            "mobile packaging does not embed bootstrap resources")
    require("MOSAIC_SKIP_BOOTSTRAP_RUNTIME_BUILD" in build,
            "iterative packaging has no explicit bootstrap reuse switch")
    require("curl.zip" in build or "$bootstrap.zip" in build,
            "packaging does not validate normalized bootstrap archives")

    for resource in ("curl", "posix-tools", "posix-shell"):
        require(resource in bundle_builder,
                f"bundle builder does not include {resource}")
    for package_id in (
        "org.mosaic.runtime.curl",
        "org.mosaic.runtime.posix-tools",
        "org.mosaic.runtime.posix-shell",
    ):
        require(package_id in bundle_builder,
                f"bundle builder does not publish {package_id}")

    require("--depends org.mosaic.runtime.posix-tools" in bundle_builder,
            "POSIX shell bundled manifest lost its utility dependency")
    require("--minimum-mosaic-abi 2" in bundle_builder,
            "POSIX shell bundled manifest lost broker ABI requirement")

    require("installBundledBootstrapArchiveAtURL" in runtime_header,
            "runtime update service does not expose bundled verified installation")
    require("ensureBundledBootstrapInstalled" in manager,
            "toolchain manager does not expose local bootstrap repair")
    require("ensureBundledBootstrapInstalled" in terminal,
            "terminal does not repair the baseline before command execution")
    require("/.local/bin:/usr/local/bin" in terminal,
            "terminal default PATH does not expose installer-managed user commands")
    require("MosaicRuntimeBundledBootstrap.mm" in cmake and
            "MosaicToolchainBundledBootstrap.mm" in cmake,
            "mobile host does not compile bundled bootstrap implementation")

    require('supports("mosaic-posix-sh")' in shell,
            "reserved sh no longer delegates to the full POSIX provider")
    require("Mosaic bootstrap is incomplete" in shell,
            "degraded shell path does not diagnose an incomplete bootstrap")

    # Installed standalone commands must survive the last installer validation
    # step (`codex --version`). CommandPath resolves the VFS path, CommandRuntime
    # carries the launcher into CommandBroker copies, and the mobile launcher
    # materializes/runs the native image only in a generation-bound runner.
    require("MOSAICCreateRunnerExecutableLauncher" in terminal,
            "terminal does not create the isolated native executable launcher")
    require("setExecutableLauncher(_executableLauncher)" in terminal,
            "terminal host does not share the native launcher with sessions")
    require("_runtimeHost->toolRegistry(), _executableLauncher" in terminal,
            "terminal CommandRuntime does not retain the native launcher")
    require("MosaicRunnerExecutableLauncher.mm" in cmake,
            "mobile host does not compile the native CLI launcher")
    require("runPathExecutable" in path_runtime and "runtime.executableLauncher()" in path_runtime,
            "PATH execution is no longer routed through ExecutableLauncher")
    for token in (
        "weakly_canonical",
        "CPU_TYPE_ARM64",
        "MH_EXECUTE",
        "MOSAICLaunchGuest",
        "MOSAICRequestGuestTermination",
        "kMaximumCapturedOutput",
    ):
        require(token in launcher, f"native launcher lost required contract: {token}")
    require("fork(" not in launcher and "execv(" not in launcher and "posix_spawn" not in launcher,
            "native launcher must not escape to host process creation")

    for slot in range(4):
        path = ROOT / f"ios/MosaicAOT/MosaicAOTSlot{slot}.entitlements"
        with path.open("rb") as handle:
            values = plistlib.load(handle)
        groups = values.get("com.apple.security.application-groups", [])
        require(f"group.dev.mosaic.runner.slot{slot}" in groups,
                f"runner Slot{slot} lost its private group")
        require("group.dev.mosaic.vfs" not in groups,
                f"runner Slot{slot} must remain isolated from the shared Mosaic VFS")

    print("bundled bootstrap contract: OK")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, subprocess.CalledProcessError) as exc:
        print(f"bundled bootstrap contract: {exc}", file=sys.stderr)
        raise SystemExit(1)
