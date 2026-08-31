/*
 * Mosaic — shared GPU surface transport contracts.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: verifies capability registration, non-global IOSurface allocation,
 *         indexed generation publication and replacement-safe RAII unbind.
 * Changelog:
 * - 2026-09-01: verify indexed replacement cannot unbind its successor.
 */
#include <mosaic/graphics/SharedSurfaceTransport.h>

#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {

struct ObservedTransport {
    uint64_t boundWindow = 0;
    uint32_t boundIndex = 0;
    void* boundObject = nullptr;
    uint32_t boundWidth = 0;
    uint32_t boundHeight = 0;
    uint64_t presentedWindow = 0;
    uint32_t presentedIndex = 0;
    uint32_t presentedGeneration = 0;
    uint64_t unboundWindow = 0;
    uint32_t unboundIndex = 0;
    uint32_t unbindCount = 0;
};

void require(bool condition, const char* message) {
    if (condition) return;
    std::cerr << "shared surface transport contract failed: " << message << '\n';
    std::exit(1);
}

int bindSurface(void* opaque,
                uint64_t window,
                void* object,
                uint32_t width,
                uint32_t height) {
    auto* observed = static_cast<ObservedTransport*>(opaque);
    if (observed == nullptr || object == nullptr) return 0;
    observed->boundWindow = window;
    observed->boundIndex = 0;
    observed->boundObject = object;
    observed->boundWidth = width;
    observed->boundHeight = height;
    return 1;
}

int presentSurface(void* opaque, uint64_t window, uint32_t generation) {
    auto* observed = static_cast<ObservedTransport*>(opaque);
    if (observed == nullptr) return 0;
    observed->presentedWindow = window;
    observed->presentedIndex = 0;
    observed->presentedGeneration = generation;
    return 1;
}

int bindIndexedSurface(void* opaque,
                       uint64_t window,
                       uint32_t index,
                       void* object,
                       uint32_t width,
                       uint32_t height) {
    auto* observed = static_cast<ObservedTransport*>(opaque);
    if (observed == nullptr || object == nullptr) return 0;
    observed->boundWindow = window;
    observed->boundIndex = index;
    observed->boundObject = object;
    observed->boundWidth = width;
    observed->boundHeight = height;
    return 1;
}

int presentIndexedSurface(void* opaque,
                          uint64_t window,
                          uint32_t index,
                          uint32_t generation) {
    auto* observed = static_cast<ObservedTransport*>(opaque);
    if (observed == nullptr) return 0;
    observed->presentedWindow = window;
    observed->presentedIndex = index;
    observed->presentedGeneration = generation;
    return 1;
}

int unbindIndexedSurface(void* opaque, uint64_t window, uint32_t index) {
    auto* observed = static_cast<ObservedTransport*>(opaque);
    if (observed == nullptr) return 0;
    observed->unboundWindow = window;
    observed->unboundIndex = index;
    ++observed->unbindCount;
    return 1;
}

}  // namespace

int main() {
#if defined(__APPLE__)
    require(MOSAICSharedSurfaceTransportAvailable() == 0,
            "transport begins disabled until a runner capability is installed");

    MOSAICSharedIOSurface* surface = MOSAICSharedIOSurfaceCreate(64, 32);
    require(surface != nullptr, "bounded BGRA IOSurface allocation succeeds");
    require(MOSAICSharedIOSurfaceGetWidth(surface) == 64 &&
                MOSAICSharedIOSurfaceGetHeight(surface) == 32,
            "shared surface dimensions are stable");
    require(MOSAICSharedIOSurfaceGetObject(surface) != nullptr,
            "shared surface exposes its retained capability object");

    ObservedTransport observed;
    MOSAICSharedSurfaceTransportSetCallbacks(&bindSurface, &presentSurface, &observed);
    require(MOSAICSharedSurfaceTransportAvailable() != 0,
            "transport becomes available only with both callbacks");

    constexpr uint64_t kWindow = 0x123456789abcdef0ull;
    require(MOSAICSharedSurfaceTransportBind(kWindow, surface) != 0,
            "bind forwards the IOSurface capability");
    require(observed.boundWindow == kWindow &&
                observed.boundObject == MOSAICSharedIOSurfaceGetObject(surface) &&
                observed.boundWidth == 64 && observed.boundHeight == 32,
            "bind forwards identity and dimensions without a pixel buffer");

    require(MOSAICSharedSurfaceTransportPresent(kWindow, 7) != 0,
            "present forwards one generation notification");
    require(observed.presentedWindow == kWindow && observed.presentedGeneration == 7,
            "present carries only window identity and generation");

    require(MOSAICSharedSurfaceTransportBind(0, surface) == 0 &&
                MOSAICSharedSurfaceTransportPresent(kWindow, 0) == 0,
            "invalid zero identities/generations fail closed");

    MOSAICSharedSurfaceTransportSetCallbacks(nullptr, nullptr, nullptr);
    require(MOSAICSharedSurfaceTransportAvailable() == 0 &&
                MOSAICSharedSurfaceTransportPresent(kWindow, 8) == 0,
            "transport teardown fails closed before callback context release");
    MOSAICSharedIOSurfaceDestroy(surface);

    observed = {};
    MOSAICSharedSurfaceTransportSetIndexedCallbacks(
        &bindIndexedSurface, &presentIndexedSurface, &observed);
    MOSAICSharedSurfaceTransportSetIndexedUnbindCallback(&unbindIndexedSurface);
    require(MOSAICSharedSurfaceTransportAvailable() != 0,
            "indexed bind/present pair activates the transport");

    constexpr uint32_t kIndex = 2;
    MOSAICSharedIOSurface* first = MOSAICSharedIOSurfaceCreate(80, 40);
    MOSAICSharedIOSurface* replacement = MOSAICSharedIOSurfaceCreate(80, 40);
    require(first != nullptr && replacement != nullptr,
            "indexed replacement surfaces allocate");
    require(MOSAICSharedSurfaceTransportBindIndexed(kWindow, kIndex, first) != 0 &&
                observed.boundIndex == kIndex,
            "indexed bind records the requested swapchain slot");
    require(MOSAICSharedSurfaceTransportBindIndexed(kWindow, kIndex, replacement) != 0,
            "same slot can be rebound to a replacement capability");

    MOSAICSharedIOSurfaceDestroy(first);
    require(observed.unbindCount == 0,
            "destroying a superseded surface cannot unbind its replacement");

    require(MOSAICSharedSurfaceTransportPresentIndexed(kWindow, kIndex, 9) != 0 &&
                observed.presentedWindow == kWindow && observed.presentedIndex == kIndex &&
                observed.presentedGeneration == 9,
            "indexed present continues through the replacement binding");

    MOSAICSharedIOSurfaceDestroy(replacement);
    require(observed.unbindCount == 1 && observed.unboundWindow == kWindow &&
                observed.unboundIndex == kIndex,
            "destroying the current surface releases exactly its host slot");

    MOSAICSharedSurfaceTransportSetIndexedUnbindCallback(nullptr);
    MOSAICSharedSurfaceTransportSetIndexedCallbacks(nullptr, nullptr, nullptr);
    require(MOSAICSharedSurfaceTransportAvailable() == 0,
            "indexed transport teardown disables future dispatch");
#else
    require(MOSAICSharedIOSurfaceCreate(64, 32) == nullptr,
            "non-Apple builds expose no IOSurface allocation");
#endif
    return 0;
}
