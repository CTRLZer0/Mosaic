#!/usr/bin/env python3
"""Collect deterministic SwiftUI ABI observations from a macOS Swift fixture.

This probe is deliberately discovery-only. It records symbols emitted by the
installed Apple toolchain and never labels them semantically executable; the
SemanticContractRegistry still requires HostExact/DifferentiallyVerified/BuiltIn
trust before runtime routing may consume an observation.
"""

from __future__ import annotations

import argparse
import json
import platform
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Iterable

SCHEMA_VERSION = 1
SWIFT_SYMBOL_RE = re.compile(r"(?:^|\s)(?P<symbol>_?\$[sS][^\s]+)$")


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="mosaic-swiftui-symbol-probe", description=__doc__)
    parser.add_argument("--fixture", required=True, type=Path, help="SwiftUI Swift source fixture")
    parser.add_argument("--output", type=Path, help="write JSON observation to this path")
    parser.add_argument("--deployment-target", default="13.0", help="macOS deployment target")
    parser.add_argument("--keep-binary", type=Path, help="optionally copy the compiled probe binary")
    return parser.parse_args(argv)


def run(command: list[str], *, text: bool = True) -> str:
    completed = subprocess.run(
        command,
        check=False,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=text,
    )
    if completed.returncode != 0:
        stderr = completed.stderr.strip() if text else ""
        raise RuntimeError(f"command failed ({completed.returncode}): {' '.join(command)}\n{stderr}")
    return completed.stdout if text else completed.stdout.decode("utf-8", errors="replace")


def xcrun(*arguments: str) -> list[str]:
    return ["xcrun", *arguments]


def normalized_swift_symbol(raw: str) -> str:
    raw = raw.strip()
    return raw if raw.startswith("_$") else f"_{raw}" if raw.startswith("$") else raw


def parse_nm_undefined(output: str) -> list[str]:
    symbols: set[str] = set()
    for line in output.splitlines():
        stripped = line.strip()
        if not stripped:
            continue
        # `nm -u` normally emits only the symbol, while some tool versions add
        # an undefined marker. Match the final Swift-mangled token in either form.
        match = SWIFT_SYMBOL_RE.search(stripped)
        if match is None:
            continue
        symbol = normalized_swift_symbol(match.group("symbol"))
        if "SwiftUI" in symbol or symbol.startswith("_$s7SwiftUI") or symbol.startswith("_$S7SwiftUI"):
            symbols.add(symbol)
    return sorted(symbols)


def demangle(symbols: Iterable[str]) -> dict[str, str]:
    result: dict[str, str] = {}
    for symbol in symbols:
        candidate = symbol[1:] if symbol.startswith("_$") else symbol
        text = run(xcrun("swift-demangle", candidate)).strip()
        # swift-demangle commonly prints `$s... ---> Human.Name`; retain only
        # the stable human-readable side when available.
        result[symbol] = text.split("--->", 1)[-1].strip() if text else ""
    return result


def toolchain_metadata() -> dict[str, str]:
    metadata: dict[str, str] = {}
    metadata["macOS"] = platform.mac_ver()[0]
    metadata["machine"] = platform.machine()
    metadata["sdkVersion"] = run(xcrun("--sdk", "macosx", "--show-sdk-version")).strip()
    metadata["sdkPath"] = run(xcrun("--sdk", "macosx", "--show-sdk-path")).strip()
    metadata["swiftVersion"] = run(xcrun("swiftc", "--version")).splitlines()[0].strip()
    return metadata


def build_fixture(fixture: Path, output: Path, deployment_target: str) -> None:
    if not fixture.is_file():
        raise RuntimeError(f"fixture does not exist: {fixture}")
    target = f"arm64-apple-macosx{deployment_target}"
    run(xcrun(
        "swiftc",
        "-parse-as-library",
        "-O",
        "-target",
        target,
        str(fixture),
        "-o",
        str(output),
    ))


def observe(fixture: Path, deployment_target: str, keep_binary: Path | None) -> dict[str, object]:
    if platform.system() != "Darwin":
        raise RuntimeError("SwiftUI symbol probing requires macOS/Xcode")
    if shutil.which("xcrun") is None:
        raise RuntimeError("xcrun is unavailable; install/select Xcode first")

    with tempfile.TemporaryDirectory(prefix="mosaic-swiftui-probe-") as temporary:
        binary = Path(temporary) / "SwiftUISceneProbe"
        build_fixture(fixture.resolve(), binary, deployment_target)
        nm_output = run(xcrun("nm", "-u", str(binary)))
        symbols = parse_nm_undefined(nm_output)
        demangled = demangle(symbols)

        if keep_binary is not None:
            keep_binary.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(binary, keep_binary)

    metadata = toolchain_metadata()
    observations = [
        {
            "framework": "SwiftUI",
            "mangled": symbol,
            "demangled": demangled.get(symbol, ""),
            "trust": "abi-only",
            "origin": "mac-oracle",
        }
        for symbol in symbols
    ]
    return {
        "schema": SCHEMA_VERSION,
        "kind": "swiftui-abi-observation",
        "fixture": fixture.name,
        "deploymentTarget": deployment_target,
        "toolchain": metadata,
        "observations": observations,
    }


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        payload = observe(args.fixture, args.deployment_target, args.keep_binary)
    except (OSError, RuntimeError) as error:
        print(f"swiftui probe: {error}", file=sys.stderr)
        return 2

    encoded = json.dumps(payload, indent=2, sort_keys=True) + "\n"
    if args.output is not None:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(encoded, encoding="utf-8")
    else:
        sys.stdout.write(encoded)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
