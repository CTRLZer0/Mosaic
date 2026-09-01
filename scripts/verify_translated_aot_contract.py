#!/usr/bin/env python3
# Mosaic — translated AOT-only architecture contract verifier.
# Copyright (C) 2026 seregonwar and Mosaic contributors.
# SPDX-License-Identifier: AGPL-3.0-only

from __future__ import annotations

import argparse
from pathlib import Path
import sys


FORBIDDEN_RUNNER_SOURCES = (
    "X86_64Decoder.cpp",
    "X86AOTCompiler.cpp",
    "TranslationEngine.cpp",
    "AArch64Encoder.cpp",
    "DebugJITProvider.cpp",
    "NativeJITProvider.cpp",
    "ExecutableMemory.cpp",
)


def fail(message: str) -> None:
    raise RuntimeError(message)


def text(path: Path) -> str:
    try:
        return path.read_text(encoding="utf-8")
    except OSError as exc:
        fail(f"cannot read {path}: {exc}")


def require(owner: Path, value: str, needle: str) -> None:
    if needle not in value:
        fail(f"{owner}: missing AOT-only contract fragment: {needle}")


def verify(root: Path) -> None:
    cmake = root / "CMakeLists.txt"
    cmake_text = text(cmake)
    require(cmake, cmake_text, 'CMAKE_SYSTEM_NAME STREQUAL "iOS" AND MOSAIC_ENABLE_EXPERIMENTAL_JIT')
    require(cmake, cmake_text, "Mosaic iOS execution is AOT-only")

    dbt_cmake = root / "src/dbt/CMakeLists.txt"
    dbt_text = text(dbt_cmake)
    require(dbt_cmake, dbt_text, "add_library(mosaic_translated_runtime STATIC")
    require(dbt_cmake, dbt_text, "add_library(mosaic_dbt STATIC")
    require(dbt_cmake, dbt_text, "MOSAIC_TRANSLATED_RUNTIME_AOT_ONLY=1")
    runtime_prefix = dbt_text.split("add_library(mosaic_translated_runtime STATIC", 1)[0]
    runtime_list = runtime_prefix.split("set(MOSAIC_TRANSLATED_RUNTIME_SOURCES", 1)[-1]
    for forbidden in FORBIDDEN_RUNNER_SOURCES:
        if forbidden in runtime_list:
            fail(f"{dbt_cmake}: runtime source set contains forbidden generator {forbidden}")

    project = root / "ios/MosaicAOT/project.yml"
    project_text = text(project)
    require(project, project_text, "- translated-runtime.yml")

    runtime_spec = root / "ios/MosaicAOT/translated-runtime.yml"
    runtime_text = text(runtime_spec)
    require(runtime_spec, runtime_text, "target: MosaicTranslatedRuntime")
    require(runtime_spec, runtime_text, "embed: true")
    require(runtime_spec, runtime_text, "PRODUCT_NAME: MTR")
    require(runtime_spec, runtime_text, "MOSAIC_TRANSLATED_RUNTIME_AOT_ONLY=1")
    for forbidden in FORBIDDEN_RUNNER_SOURCES:
        if forbidden in runtime_text:
            fail(f"{runtime_spec}: runner runtime contains forbidden source {forbidden}")

    dispatcher = root / "src/dbt/include/mosaic/dbt/TranslatedDispatcher.h"
    dispatcher_text = text(dispatcher)
    require(dispatcher, dispatcher_text, "AOTCoverageFailure")
    if "MissingTarget" in dispatcher_text:
        fail(f"{dispatcher}: runtime target gaps must not retain fallback terminology")

    session = root / "src/dbt/src/TranslatedExecutionSession.cpp"
    session_text = text(session)
    require(session, session_text, "Strict AOT-only invariant")
    require(session, session_text, "DispatchAction::AOTCoverageFailure")

    runtime_c = root / "src/dbt/include/mosaic/dbt/TranslatedRuntimeC.h"
    runtime_c_text = text(runtime_c)
    require(runtime_c, runtime_c_text, "int32_t mosaic_translated_carrier_probe")
    if "bool mosaic_translated_carrier_probe" in runtime_c_text:
        fail(f"{runtime_c}: carrier probe ABI must not rely on language bool representation")

    bridge = root / "ios/MosaicAOT/Sources/MosaicTranslatedRuntimeBridge.swift"
    bridge_text = text(bridge)
    require(bridge, bridge_text, "MosaicTranslatedCarrierProbe")
    require(bridge, bridge_text, ") -> Int32")
    require(bridge, bridge_text, "functions.probe(imageHeader) != 0")
    require(bridge, bridge_text, "mosaicTranslatedAOTCoverageFailure")
    require(bridge, bridge_text, "Frameworks/MTR.framework/MTR")
    require(bridge, bridge_text, "runIfCarrier")

    handler = root / "ios/MosaicAOT/Sources/MosaicAOTRunnerHandler.swift"
    handler_text = text(handler)
    require(handler, handler_text, "MosaicTranslatedRuntimeBridge.runIfCarrier")

    preparation = root / "apps/mobile-host/src/runtime/launch/MosaicTranslatedGuestPreparation.mm"
    preparation_text = text(preparation)
    require(preparation, preparation_text, "TranslatedAOTPreparationService")
    require(preparation, preparation_text, "TranslatedMachOCarrierBuilder")
    require(preparation, preparation_text, "MOSAICSignNativeMachO")
    if "mprotect" in preparation_text or "MAP_JIT" in preparation_text:
        fail(f"{preparation}: translated mobile preparation must not create executable memory")

    status_doc = root / "docs/x86/AOT_ONLY.md"
    status_text = text(status_doc)
    require(status_doc, status_text, "runner never translates x86 instructions after guest launch begins")
    require(status_doc, status_text, "AOT coverage failure")


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify Mosaic's translated AOT-only contract")
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    try:
        verify(args.root.resolve())
    except RuntimeError as exc:
        print(f"translated AOT contract: FAIL: {exc}", file=sys.stderr)
        return 1
    print("translated AOT contract: OK — compiler pre-launch, executor-only runners, no JIT fallback")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
