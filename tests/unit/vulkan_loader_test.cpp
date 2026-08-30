/*
 * Mosaic — Vulkan loader compatibility contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/graphics/GraphicsBridge.h>

#include <cstdint>
#include <iostream>

extern "C" {
typedef int32_t MosaicVkResult;
typedef void* MosaicVkInstance;
typedef void (*MosaicPFN_vkVoidFunction)(void);

MosaicPFN_vkVoidFunction vkGetInstanceProcAddr(MosaicVkInstance instance, const char* name);
MosaicVkResult vkCreateInstance(const void* createInfo, const void* allocator,
                                MosaicVkInstance* instance);
MosaicVkResult vkEnumerateInstanceVersion(uint32_t* apiVersion);
}

namespace {
int fail(const char* message) {
    std::cerr << "vulkan_loader_test: " << message << '\n';
    return 1;
}
}  // namespace

int main() {
    if (vkGetInstanceProcAddr(nullptr, nullptr) != nullptr ||
        vkGetInstanceProcAddr(nullptr, "") != nullptr) {
        return fail("proc-address lookup accepted an empty symbol name");
    }

    const bool moltenVK =
        mosaic::graphics::GraphicsBridge::supportsBackend(
            mosaic::graphics::Backend::MoltenVK);

    uint32_t version = 0;
    const MosaicVkResult versionResult = vkEnumerateInstanceVersion(&version);
    if (!moltenVK) {
        // Vulkan 1.0 did not require vkEnumerateInstanceVersion. Mosaic returns
        // a conservative 1.0 capability instead of crashing when the optional
        // provider is absent.
        if (versionResult != 0 || version != (1u << 22u)) {
            return fail("missing MoltenVK did not produce the Vulkan 1.0 fallback");
        }

        MosaicVkInstance instance = reinterpret_cast<MosaicVkInstance>(uintptr_t{1});
        if (vkCreateInstance(nullptr, nullptr, &instance) != -3 || instance != nullptr) {
            return fail("missing MoltenVK did not fail vkCreateInstance deterministically");
        }
    } else {
        if (versionResult != 0 || version == 0) {
            return fail("available MoltenVK did not report a Vulkan API version");
        }
        if (vkGetInstanceProcAddr(nullptr, "vkCreateInstance") == nullptr) {
            return fail("available MoltenVK did not expose vkCreateInstance");
        }
    }

    std::cout << "vulkan loader contracts: ok\n";
    return 0;
}
