/*
 * Mosaic — CPython runtime provider.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 * Module: ABI-v1 wrapper around the official CPython embedding entry point.
 * Changelog:
 * - 2026-08-29: resolve packaged PYTHONHOME/site-packages and pip aliases.
 * - 2026-08-29: initial provider.
 */
#include <mosaic/runtime/RuntimeProviderABI.h>
#include "../common/MosaicProviderStdio.h"

#include <Python.h>
#include <dlfcn.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

#ifndef MOSAIC_PYTHON_RUNTIME_VERSION
#define MOSAIC_PYTHON_RUNTIME_VERSION PY_VERSION
#endif

namespace {
using namespace mosaic::runtime::provider;

std::atomic<InvocationState*> activeInvocation{nullptr};

std::filesystem::path packageRoot() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<const void*>(&packageRoot), &info) == 0 || info.dli_fname == nullptr) return {};
    return std::filesystem::path(info.dli_fname).parent_path().parent_path();
}

void configurePythonPackageEnvironment() {
    const auto root = packageRoot();
    if (root.empty()) return;
    const auto pythonHome = root / "python";
    const auto sitePackages = pythonHome / "site-packages";
    if (getenv("PYTHONHOME") == nullptr) setenv("PYTHONHOME", pythonHome.c_str(), 1);
    if (getenv("PYTHONPATH") == nullptr && std::filesystem::is_directory(sitePackages)) {
        setenv("PYTHONPATH", sitePackages.c_str(), 1);
    }
    if (getenv("PYTHONUTF8") == nullptr) setenv("PYTHONUTF8", "1", 1);
    if (getenv("PYTHONDONTWRITEBYTECODE") == nullptr) setenv("PYTHONDONTWRITEBYTECODE", "1", 1);
}

int runPython(const MosaicRuntimeRequestV1* request, const MosaicRuntimeHostV1* host) {
    ValidatedRequest validated;
    if (!validHostABI(host) || !validateRequest(request, validated)) return 126;
    InvocationState state;
    InvocationState* expected = nullptr;
    if (!activeInvocation.compare_exchange_strong(expected, &state)) return 125;
    host->set_invocation_context(host->context, &state);
    if (!applyEnvironment(validated)) {
        host->set_invocation_context(host->context, nullptr);
        activeInvocation.store(nullptr);
        return 126;
    }
    configurePythonPackageEnvironment();
    StdioBridge stdio(host);
    if (!stdio.start(&state)) {
        host->set_invocation_context(host->context, nullptr);
        activeInvocation.store(nullptr);
        return 126;
    }

    std::vector<std::string> storage;
    auto argv = mutableArgv(validated, storage);
    // `pip`/`pip3` are aliases of the same provider package. Rewriting them to
    // `python -m pip` avoids shipping a second interpreter entry point.
    if (!storage.empty() && (storage[0] == "pip" || storage[0] == "pip3")) {
        std::vector<std::string> pipStorage;
        pipStorage.reserve(storage.size() + 2);
        pipStorage.emplace_back("python");
        pipStorage.emplace_back("-m");
        pipStorage.emplace_back("pip");
        for (size_t index = 1; index < storage.size(); ++index) pipStorage.push_back(storage[index]);
        storage = std::move(pipStorage);
        argv.clear();
        for (auto& value : storage) argv.push_back(value.data());
        argv.push_back(nullptr);
    }

    const int result = Py_BytesMain(static_cast<int>(storage.size()), argv.data());
    stdio.stop();
    host->set_invocation_context(host->context, nullptr);
    activeInvocation.store(nullptr);
    return result;
}

void stopPython(void* context) {
    auto* state = static_cast<InvocationState*>(context);
    if (state != nullptr) state->stopRequested.store(true);
    // CPython's signal machinery checks SIGINT at bytecode safe points.
    raise(SIGINT);
}

const MosaicRuntimeProviderV1 provider{
    MOSAIC_RUNTIME_PROVIDER_ABI_V1,
    "org.mosaic.runtime.python",
    MOSAIC_PYTHON_RUNTIME_VERSION,
    (1ull << 0) | (1ull << 1) | (1ull << 2) | (1ull << 3) | (1ull << 4),
    runPython,
    stopPython,
};
}  // namespace

extern "C" const MosaicRuntimeProviderV1* mosaic_runtime_provider_v1(void) {
    return &provider;
}
