/*
 * Mosaic — Metal runtime feature discovery
 * Copyright (C) 2026 Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/gpuexec/MetalRuntimeFeatures.h>

#if defined(__APPLE__)
#include <dlfcn.h>
#include <objc/objc.h>
#include <objc/runtime.h>

#include <cstring>
#endif

namespace mosaic::gpuexec {

#if defined(__APPLE__)
namespace {

using CreateDefaultDevice = id (*)();

[[nodiscard]] bool respondsTo(Class type, const char* selectorName) noexcept {
    if (type == Nil || selectorName == nullptr) return false;
    const SEL selector = sel_registerName(selectorName);
    return selector != nullptr && class_respondsToSelector(type, selector);
}

[[nodiscard]] bool classPresent(const char* className) noexcept {
    return className != nullptr && objc_getClass(className) != Nil;
}

[[nodiscard]] bool protocolPresent(const char* protocolName) noexcept {
    return protocolName != nullptr && objc_getProtocol(protocolName) != nullptr;
}

}  // namespace
#endif

MetalRuntimeFeatures probeMetalRuntimeFeatures() noexcept {
    MetalRuntimeFeatures features;

#if defined(__APPLE__)
    void* metal = dlopen("/System/Library/Frameworks/Metal.framework/Metal",
                         RTLD_LAZY | RTLD_LOCAL);
    if (metal == nullptr) return features;

    void* symbol = dlsym(metal, "MTLCreateSystemDefaultDevice");
    CreateDefaultDevice createDevice = nullptr;
    static_assert(sizeof(createDevice) == sizeof(symbol));
    std::memcpy(&createDevice, &symbol, sizeof(createDevice));
    if (createDevice == nullptr) {
        dlclose(metal);
        return features;
    }

    id device = createDevice();
    if (device == nil) {
        dlclose(metal);
        return features;
    }

    features.metalDevice = true;
    const Class deviceClass = object_getClass(device);

    features.metal4CommandQueue =
        respondsTo(deviceClass, "newMTL4CommandQueue");
    features.metal4CommandQueueDescriptor =
        respondsTo(deviceClass, "newMTL4CommandQueueWithDescriptor:error:");
    features.commandAllocators =
        respondsTo(deviceClass, "newCommandAllocator");
    features.metal4CommandBufferFactory =
        respondsTo(deviceClass, "newCommandBuffer");
    features.argumentTables =
        respondsTo(deviceClass, "newArgumentTableWithDescriptor:error:");

    // Feedback is part of the Metal 4 queue contract. Probe both the concrete
    // options class and feedback protocol to avoid treating a stray symbol as
    // a complete usable surface.
    features.commitFeedback =
        classPresent("MTL4CommitOptions") && protocolPresent("MTL4CommitFeedback");

    features.compilerControl =
        respondsTo(deviceClass, "newCompilerWithDescriptor:error:");
    features.pipelineDataSetHarvesting =
        respondsTo(deviceClass, "newPipelineDataSetSerializerWithDescriptor:");
    features.stitchedLibraries =
        respondsTo(deviceClass, "newLibraryWithStitchedDescriptor:error:");
    features.binaryArchives =
        respondsTo(deviceClass, "newBinaryArchiveWithDescriptor:error:");
    features.metal4Archives =
        respondsTo(deviceClass, "newArchiveWithURL:error:");
    features.dynamicLibraries =
        respondsTo(deviceClass, "supportsDynamicLibraries");

    features.residencySets =
        respondsTo(deviceClass, "newResidencySetWithDescriptor:error:");
    features.placementSparseBuffers =
        respondsTo(deviceClass, "newBufferWithLength:options:placementSparsePageSize:");
    features.gpuTimestampFrequency =
        respondsTo(deviceClass, "queryTimestampFrequency");

    dlclose(metal);
#endif

    return features;
}

}  // namespace mosaic::gpuexec
