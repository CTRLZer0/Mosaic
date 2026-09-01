/*
 * Mosaic — experimental Android ELF constructor bootstrap.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Executes dependency-ordered DT_INIT and DT_INIT_ARRAY constructors
 *         through Mosaic's native call gate after relocation.
 * Changelog:
 * - 2026-09-01: initial one-shot native constructor lifecycle contract.
 */
#pragma once

#include <cstddef>

#include <mosaic/android/AndroidJniBootstrap.h>
#include <mosaic/android/AndroidNativeLoader.h>
#include <mosaic/core/Status.h>

namespace mosaic::android {

struct AndroidNativeInitializerReport {
    size_t librariesInitialized = 0;
    size_t alreadyInitialized = 0;
    size_t initFunctionsCalled = 0;
    size_t initArrayFunctionsCalled = 0;
    size_t initArrayEntriesSkipped = 0;
};

/// Runs constructors in the dependency-first load-group order produced by the
/// native link planner. Every library is one-shot: successfully completed
/// constructors set `initialized` and subsequent calls skip that library.
///
/// DT_INIT executes before DT_INIT_ARRAY. Array entries are read from the
/// relocated materialized image, so RELATIVE/symbol relocations have already
/// produced final call-gate addresses. Null and -1 sentinel entries are skipped.
core::Status initializeAndroidNativeNamespace(
    AndroidNativeLoadedNamespace& loaded,
    AndroidNativeCallGate& callGate,
    AndroidNativeInitializerReport& out);

}  // namespace mosaic::android
