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

}  // namespace

extern "C" {

void MOSAICSharedSurfaceTransportSetCallbacks(
    MOSAICSharedSurfaceBindCallback bind_callback,
    MOSAICSharedSurfacePresentCallback present_callback,
    void* context) {
    std::lock_guard lock(transportMutex());
    auto& state = transportState();
    state.bind = bind_callback;
    state.present = present_callback;
    state.context = context;
}

int MOSAICSharedSurfaceTransportAvailable(void) {
    std::lock_guard lock(transportMutex());
    const auto& state = transportState();
    return state.bind != nullptr && state.present != nullptr ? 1 : 0;
}

int MOSAICSharedSurfaceTransportBind(uint64_t window_key,
                                     MOSAICSharedIOSurface* surface) {
    if (window_key == 0 || surface == nullptr) return 0;
    MOSAICSharedSurfaceBindCallback callback = nullptr;
    void* context = nullptr;
    {
        std::lock_guard lock(transportMutex());
        const auto& state = transportState();
        callback = state.bind;
        context = state.context;
    }
    if (callback == nullptr) return 0;
    void* object = MOSAICSharedIOSurfaceGetObject(surface);
    if (object == nullptr) return 0;
    return callback(context, window_key, object,
                    MOSAICSharedIOSurfaceGetWidth(surface),
                    MOSAICSharedIOSurfaceGetHeight(surface));
}

int MOSAICSharedSurfaceTransportPresent(uint64_t window_key,
                                        uint32_t generation) {
    if (window_key == 0 || generation == 0) return 0;
    MOSAICSharedSurfacePresentCallback callback = nullptr;
    void* context = nullptr;
    {
        std::lock_guard lock(transportMutex());
        const auto& state = transportState();
        callback = state.present;
        context = state.context;
    }
    return callback != nullptr ? callback(context, window_key, generation) : 0;
}

}  // extern "C"
