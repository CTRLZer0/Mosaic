#!/usr/bin/env python3
"""Collect deterministic SwiftUI ABI observations from a macOS oracle corpus.

The default corpus is Mosaic Compatibility Studio, a real repository-owned
SwiftUI macOS application. Focused source fixtures and prebuilt binaries remain
available for narrow probes. Observations are discovery-only and never become
executable semantic contracts without the normal Mosaic trust promotion path.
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

SCHEMA_VERSION = 2
DEFAULT_CORPUS = "compatibility-studio"
SWIFT_SYMBOL_RE = re.compile(r"(?:^|\s)(?P<symbol>_?\$[sS][^\s]+)$")


def repository_root() -> Path:
    script = Path(__file__).resolve()
    for parent in script.parents:
        if (parent / "macos" / "project.yml").is_file():
            return parent
    return Path.cwd()


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="mosaic-swiftui-symbol-probe", description=__doc__)
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--fixture", type=Path, help="compile one focused SwiftUI Swift source fixture")
    source.add_argument("--binary", type=Path, help="inspect an already-built macOS executable")
    source.add_argument(
        "--corpus",
        choices=[DEFAULT_CORPUS],
        help=f"repository-owned oracle corpus (default: {DEFAULT_CORPUS})",
    )
    parser.add_argument("--repo-root", type=Path, default=repository_root(),
                        help="Mosaic repository root used by repository-owned corpora")
    parser.add_argument("--output", type=Path, help="write JSON observation to this path")
    parser.add_argument("--deployment-target", default="14.0", help="macOS deployment target")
    parser.add_argument("--keep-binary", type=Path, help="optionally copy the inspected binary")
    return parser.parse_args(argv)


def run(command: list[str], *, cwd: Path | None = None, text: bool = True) -> str:
    completed = subprocess.run(
        command,
        check=False,
        cwd=str(cwd) if cwd is not None else None,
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
        result[symbol] = text.split("--->", 1)[-1].strip() if text else ""
    return result


def toolchain_metadata() -> dict[str, str]:
    return {
        "macOS": platform.mac_ver()[0],
        "machine": platform.machine(),
        "sdkVersion": run(xcrun("--sdk", "macosx", "--show-sdk-version")).strip(),
        "sdkPath": run(xcrun("--sdk", "macosx", "--show-sdk-path")).strip(),
        "swiftVersion": run(xcrun("swiftc", "--version")).splitlines()[0].strip(),
        "xcodeVersion": " | ".join(run(["xcodebuild", "-version"]).splitlines()),
    }


def require_macos_toolchain() -> None:
    if platform.system() != "Darwin":
        raise RuntimeError("SwiftUI symbol probing requires macOS/Xcode")
    if shutil.which("xcrun") is None or shutil.which("xcodebuild") is None:
        raise RuntimeError("Xcode command-line tools are unavailable")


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
        str(fixture.resolve()),
        "-o",
        str(output),
    ))


def build_compatibility_studio(repo_root: Path, temporary: Path) -> Path:
    spec = repo_root.resolve() / "macos" / "project.yml"
    if not spec.is_file():
        raise RuntimeError(f"Compatibility Studio project spec is missing: {spec}")
    if shutil.which("xcodegen") is None:
        raise RuntimeError("xcodegen is required to build the Compatibility Studio oracle corpus")

    project = temporary / "MosaicCompatibilityStudio.xcodeproj"
    derived_data = temporary / "DerivedData"
    run([
        "xcodegen",
        "generate",
        "--spec",
        str(spec),
        "--project",
        str(project),
    ])
    run([
        "xcodebuild",
        "-project",
        str(project),
        "-scheme",
        "CompatibilityStudio",
        "-configuration",
        "Release",
        "-derivedDataPath",
        str(derived_data),
        "CODE_SIGNING_ALLOWED=NO",
        "CODE_SIGNING_REQUIRED=NO",
        "build",
    ])

    products = derived_data / "Build" / "Products"
    candidates = sorted(products.rglob("Mosaic Compatibility Studio.app"))
    for application in candidates:
        executable = application / "Contents" / "MacOS" / "Mosaic Compatibility Studio"
        if executable.is_file():
            return executable
    raise RuntimeError("Compatibility Studio built successfully but its executable was not found")


def resolve_oracle_binary(
    args: argparse.Namespace,
    temporary: Path,
) -> tuple[Path, dict[str, str]]:
    if args.fixture is not None:
        output = temporary / "SwiftUISceneProbe"
        build_fixture(args.fixture, output, args.deployment_target)
        return output, {
            "kind": "fixture",
            "name": args.fixture.name,
        }

    if args.binary is not None:
        binary = args.binary.resolve()
        if not binary.is_file():
            raise RuntimeError(f"binary does not exist: {binary}")
        return binary, {
            "kind": "binary",
            "name": binary.name,
        }

    corpus = args.corpus or DEFAULT_CORPUS
    if corpus != DEFAULT_CORPUS:
        raise RuntimeError(f"unsupported SwiftUI oracle corpus: {corpus}")
    binary = build_compatibility_studio(args.repo_root, temporary)
    return binary, {
        "kind": "corpus",
        "name": DEFAULT_CORPUS,
        "project": "macos/project.yml",
        "target": "CompatibilityStudio",
        "binary": binary.name,
    }


def observe(args: argparse.Namespace) -> dict[str, object]:
    require_macos_toolchain()

    with tempfile.TemporaryDirectory(prefix="mosaic-swiftui-probe-") as temporary_name:
        temporary = Path(temporary_name)
        binary, source = resolve_oracle_binary(args, temporary)
        nm_output = run(xcrun("nm", "-u", str(binary)))
        symbols = parse_nm_undefined(nm_output)
        demangled = demangle(symbols)

        if args.keep_binary is not None:
            args.keep_binary.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(binary, args.keep_binary)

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
        "source": source,
        "deploymentTarget": args.deployment_target,
        "toolchain": toolchain_metadata(),
        "observations": observations,
    }


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        payload = observe(args)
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
