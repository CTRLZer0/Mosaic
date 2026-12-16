// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <mosaic/exec/AArch64HostCallBridge.h>
#include <mosaic/exec/ExecutableMemory.h>
#include <mosaic/exec/ExecutionProvider.h>
#include <mosaic/runtime/ApplicationRuntime.h>

namespace mosaic::runtime::detail {

struct DynamicGuestExecutionState {
    // Mirrors a recursive dynamic-loader lock: one thread publishes/initializes a
    // closure at a time, while constructors on that same thread may reenter dlopen.
    std::recursive_mutex mutex;
    const PreparedApplication* bootstrap = nullptr;
    exec::JITCapabilities executionCapabilities{};
    exec::AArch64HostCallBridge* bridge = nullptr;
    std::weak_ptr<void> platformSystemProviderState;
    std::vector<exec::AArch64GuestMemoryRegion>* persistentMemory = nullptr;
    bool allowUnverifiedSignatures = false;
    size_t bridgeMappedBytes = 0;

    std::function<core::Status(const loader::MappedImage&)> registerUnwind;
    std::function<core::Status(const loader::MappedImage&)> notifyImageAdded;
    std::function<core::Status(const loader::MappedImage&, std::string_view)> runInitializers;
    std::function<core::Status(const loader::MappedImage&)> registerTerminators;

    std::set<std::string> loadedPaths;
    std::deque<PreparedGuestImage> images;
    std::vector<std::shared_ptr<exec::ExecutableMemory>> memories;
    std::vector<std::shared_ptr<void>> retainedRuntimeObjects;
    std::unordered_map<std::string,
        std::unordered_map<std::string, uint64_t>> guestExports;

    std::unordered_map<std::string, uint64_t> handlesByPath;
    std::unordered_map<uint64_t, std::string> pathsByHandle;
    std::unordered_map<uint64_t, size_t> handleReferences;
    uint64_t nextHandle = 0x4d53000000000001ULL;
};

}  // namespace mosaic::runtime::detail
