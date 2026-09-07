#!/usr/bin/env python3
"""Attack the generation-bound cooperative permission gate."""
from pathlib import Path
import errno
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SYS = ROOT / "src/compatibility/shims/ios/system"
HARNESS = ROOT / "tests/sandbox_permission_gate_security_harness.c"
CC = shutil.which("clang") or shutil.which("cc")
if CC is None:
    raise SystemExit("C compiler unavailable")


def compile_harness(directory: Path) -> Path:
    output = directory / "permission_gate_security"
    subprocess.run([
        CC, "-std=c11", "-D_DARWIN_C_SOURCE", "-D_POSIX_C_SOURCE=200809L",
        "-I", str(SYS), str(HARNESS),
        str(SYS / "MosaicSandboxRuntimeConfig.c"),
        str(SYS / "MosaicSandboxPermissionGate.c"),
        "-o", str(output),
    ], check=True)
    return output


def run_case(executable: Path, root: Path, scenario: str) -> None:
    control = root / f"control-{scenario}"
    workspace = root / f"workspace-{scenario}"
    control.mkdir()
    workspace.mkdir()
    resource = workspace / "target.txt"
    if scenario == "symlink-target-swap":
        target = workspace / "symlink-target.txt"
        target.write_text("trusted", encoding="utf-8")
        resource.symlink_to(target)
    elif scenario != "parent-swap":
        resource.write_text("trusted", encoding="utf-8")
    result = subprocess.run([
        str(executable), scenario, str(control), str(resource)
    ], text=True, capture_output=True)
    if result.returncode != 0:
        raise AssertionError(
            f"{scenario} failed rc={result.returncode} "
            f"stdout={result.stdout!r} stderr={result.stderr!r}"
        )


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="mosaic-permission-gate-") as tmp:
        root = Path(tmp)
        executable = compile_harness(root)
        for scenario in [
            "allow",
            "deny",
            "wrong-identity",
            "replay",
            "file-swap",
            "parent-swap",
            "symlink-target-swap",
            "response-confusion",
            "response-symlink",
        ]:
            run_case(executable, root, scenario)
    print("mosaic sandbox permission-gate security contract passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
