"""Contract: in-process exec changes identity without widening frozen sandbox authority."""
from pathlib import Path
import shutil, subprocess, tempfile, textwrap

ROOT = Path(__file__).resolve().parents[1]
SYS = ROOT / "src/compatibility/shims/ios/system"
CC = shutil.which("clang") or shutil.which("cc")
if CC is None:
    raise SystemExit("C compiler unavailable")

SOURCE = r'''
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "MosaicSandboxFastPath.h"
#include "MosaicSandboxRuntimeConfig.h"
int main(int argc, char** argv) {
    if (argc != 5) return 64;
    setenv("MOSAIC_GUEST_BUNDLE_PATH", argv[1], 1);
    setenv("MOSAIC_GUEST_EXECUTABLE_PATH", argv[2], 1);
    if (!mosaicSandboxFreezeEnvironment()) return 65;
    char current[4096] = {0}, resolved[4096] = {0};
    if (!mosaicRuntimeCopyGuestExecutablePath(current, sizeof(current))) return 66;
    printf("initial=%d\n", strcmp(current, argv[2]) == 0);
    setenv("MOSAIC_GUEST_EXECUTABLE_PATH", "/tmp/attacker", 1);
    printf("frozen=%d\n", strcmp(mosaicSandboxConfigValue("MOSAIC_GUEST_EXECUTABLE_PATH"), argv[2]) == 0);
    if (!mosaicRuntimeCopyGuestExecutablePath(current, sizeof(current))) return 67;
    printf("tamper=%d\n", strcmp(current, argv[2]) == 0);
    if (!mosaicRuntimeSetGuestExecutablePath(argv[3])) return 68;
    if (!mosaicRuntimeCopyGuestExecutablePath(current, sizeof(current))) return 69;
    printf("exec=%d\n", strcmp(current, argv[3]) == 0);
    printf("authority=%d\n", strcmp(mosaicSandboxConfigValue("MOSAIC_GUEST_EXECUTABLE_PATH"), argv[2]) == 0);
    return 0;
}
'''

def main() -> int:
    with tempfile.TemporaryDirectory(prefix="mosaic-exec-identity-") as tmp:
        root = Path(tmp); bundle = root / "Guest.app"
        launcher = bundle / "Contents/MacOS/Launcher"
        payload = bundle / "Contents/Resources/bin/payload"
        resource = bundle / "Contents/Resources/share/probe.txt"
        for p in (launcher, payload, resource):
            p.parent.mkdir(parents=True, exist_ok=True); p.write_text("x")
        source = root / "contract.c"; source.write_text(textwrap.dedent(SOURCE))
        exe = root / "contract"
        subprocess.run([CC, "-std=c11", "-D_DARWIN_C_SOURCE", "-D_POSIX_C_SOURCE=200809L",
                        "-I", str(SYS), str(source), str(SYS / "MosaicSandboxRuntimeConfig.c"),
                        "-o", str(exe)], check=True)
        result = subprocess.run([str(exe), str(bundle), str(launcher), str(payload), str(resource.resolve())],
                                check=True, text=True, capture_output=True)
        values = dict(line.split("=", 1) for line in result.stdout.splitlines())
        failed = [name for name in ("initial", "frozen", "tamper", "exec", "authority") if values.get(name) != "1"]
        if failed: raise AssertionError(f"exec identity contract failed {failed}: {values}")
    print("mosaic exec process identity contract passed")
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
