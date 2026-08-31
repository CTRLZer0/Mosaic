/*
 * Mosaic — cross-process shared GPU surface transport implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/graphics/SharedSurfaceTransport.h>

#include <mutex>

namespace {

struct TransportState {
    MOSAICSharedSurfaceBindCallback bind = nullptr;
    MOSAICSharedSurfacePresentCallback present = nullptr;
    MOSAICSharedSurfaceIndexedBindCallback indexedBind = nullptr;
    MOSAICSharedSurfaceIndexedPresentCallback indexedPresent = nullptr;
    void* context = nullptr;
};

std::mutex& transportMutex() {
    static auto* mutex = new std::mutex;
    return *mutex;
}

TransportState& transportState() {
    static auto* state = new TransportState;
    return *state;
}

bool validIndex(uint32_t index) noexcept {
    return index <= MOSAIC_SHARED_SURFACE_MAX_INDEX;
}

}  // namespace

extern "C" {

void MOSAICSharedSurfaceTransportSetCallbacks(
    MOSAICSharedSurfaceBindCallback bind_callback,
    MOSAICSharedSurfacePresentCallback present_callback,
    void* context) {
    std::lock_guard lock(transportMutex());
    auto& state = transportState();
    state = {};
    state.bind = bind_callback;
    state.present = present_callback;
    state.context = context;
}

void MOSAICSharedSurfaceTransportSetIndexedCallbacks(
    MOSAICSharedSurfaceIndexedBindCallback bind_callback,
    MOSAICSharedSurfaceIndexedPresentCallback present_callback,
    void* context) {
    std::lock_guard lock(transportMutex());
    auto& state = transportState();
    state = {};
    state.indexedBind = bind_callback;
    state.indexedPresent = present_callback;
    state.context = context;
}

int MOSAICSharedSurfaceTransportAvailable(void) {
    std::lock_guard lock(transportMutex());
    const auto& state = transportState();
    const bool legacy = state.bind != nullptr && state.present != nullptr;
    const bool indexed = state.indexedBind != nullptr && state.indexedPresent != nullptr;
    return legacy || indexed ? 1 : 0;
}

int MOSAICSharedSurfaceTransportBindIndexed(uint64_t window_key,
                                            uint32_t surface_index,
                                            MOSAICSharedIOSurface* surface) {
    if (window_key == 0 || !validIndex(surface_index) || surface == nullptr) return 0;

    MOSAICSharedSurfaceIndexedBindCallback indexed = nullptr;
    MOSAICSharedSurfaceBindCallback legacy = nullptr;
    void* context = nullptr;
    {
        std::lock_guard lock(transportMutex());
        const auto& state = transportState();
        indexed = state.indexedBind;
        legacy = state.bind;
        context = state.context;
    }

    void* object = MOSAICSharedIOSurfaceGetObject(surface);
    if (object == nullptr) return 0;
    const uint32_t width = MOSAICSharedIOSurfaceGetWidth(surface);
    const uint32_t height = MOSAICSharedIOSurfaceGetHeight(surface);
    if (indexed != nullptr) {
        return indexed(context, window_key, surface_index, object, width, height);
    }
    if (surface_index == 0 && legacy != nullptr) {
        return legacy(context, window_key, object, width, height);
    }
    return 0;
}

int MOSAICSharedSurfaceTransportPresentIndexed(uint64_t window_key,
                                               uint32_t surface_index,
                                               uint32_t generation) {
    if (window_key == 0 || !validIndex(surface_index) || generation == 0) return 0;

    MOSAICSharedSurfaceIndexedPresentCallback indexed = nullptr;
    MOSAICSharedSurfacePresentCallback legacy = nullptr;
    void* context = nullptr;
    {
        std::lock_guard lock(transportMutex());
        const auto& state = transportState();
        indexed = state.indexedPresent;
        legacy = state.present;
        context = state.context;
    }
    if (indexed != nullptr) {
        return indexed(context, window_key, surface_index, generation);
    }
    if (surface_index == 0 && legacy != nullptr) {
        return legacy(context, window_key, generation);
    }
    return 0;
}

int MOSAICSharedSurfaceTransportBind(uint64_t window_key,
                                     MOSAICSharedIOSurface* surface) {
    return MOSAICSharedSurfaceTransportBindIndexed(window_key, 0, surface);
}

int MOSAICSharedSurfaceTransportPresent(uint64_t window_key,
                                        uint32_t generation) {
    return MOSAICSharedSurfaceTransportPresentIndexed(window_key, 0, generation);
}

}  // extern "C"
