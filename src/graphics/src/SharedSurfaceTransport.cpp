/*
 * Mosaic — cross-process shared GPU surface transport implementation.
 * Copyright (C) 2026 Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Changelog:
 * - 2026-09-01: track current indexed bindings and unbind them on surface release.
 */
#include <mosaic/graphics/SharedSurfaceTransport.h>

#include <algorithm>
#include <mutex>
#include <vector>

namespace {

struct BindingRecord {
    MOSAICSharedIOSurface* surface = nullptr;
    uint64_t window = 0;
    uint32_t index = 0;
};

struct TransportState {
    MOSAICSharedSurfaceBindCallback bind = nullptr;
    MOSAICSharedSurfacePresentCallback present = nullptr;
    MOSAICSharedSurfaceIndexedBindCallback indexedBind = nullptr;
    MOSAICSharedSurfaceIndexedPresentCallback indexedPresent = nullptr;
    MOSAICSharedSurfaceIndexedUnbindCallback indexedUnbind = nullptr;
    void* context = nullptr;
    std::vector<BindingRecord> bindings;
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

void forgetBindingForSurfaceLocked(TransportState& state,
                                   MOSAICSharedIOSurface* surface) {
    state.bindings.erase(
        std::remove_if(state.bindings.begin(), state.bindings.end(),
                       [&](const BindingRecord& record) {
                           return record.surface == surface;
                       }),
        state.bindings.end());
}

void recordBindingLocked(TransportState& state,
                         MOSAICSharedIOSurface* surface,
                         uint64_t window,
                         uint32_t index) {
    // A slot replacement makes the previous surface stale locally before its
    // destructor runs. This prevents old RAII owners from unbinding the new
    // capability when they are released after a successful resize/recreate.
    state.bindings.erase(
        std::remove_if(state.bindings.begin(), state.bindings.end(),
                       [&](const BindingRecord& record) {
                           return record.surface == surface ||
                                  (record.window == window && record.index == index);
                       }),
        state.bindings.end());
    state.bindings.push_back({surface, window, index});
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

void MOSAICSharedSurfaceTransportSetIndexedUnbindCallback(
    MOSAICSharedSurfaceIndexedUnbindCallback unbind_callback) {
    std::lock_guard lock(transportMutex());
    transportState().indexedUnbind = unbind_callback;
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
    int result = 0;
    if (indexed != nullptr) {
        result = indexed(context, window_key, surface_index, object, width, height);
    } else if (surface_index == 0 && legacy != nullptr) {
        result = legacy(context, window_key, object, width, height);
    }
    if (result != 0) {
        std::lock_guard lock(transportMutex());
        auto& state = transportState();
        // Only record if the callback family/context did not change while the
        // callback ran. Teardown/reinstall wins over an in-flight bind.
        const bool sameIndexed = indexed != nullptr && state.indexedBind == indexed &&
                                 state.context == context;
        const bool sameLegacy = legacy != nullptr && state.bind == legacy &&
                                state.context == context;
        if (sameIndexed || sameLegacy) {
            recordBindingLocked(state, surface, window_key, surface_index);
        } else {
            result = 0;
        }
    }
    return result;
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

int MOSAICSharedSurfaceTransportUnbindSurface(MOSAICSharedIOSurface* surface) {
    if (surface == nullptr) return 0;

    MOSAICSharedSurfaceIndexedUnbindCallback callback = nullptr;
    void* context = nullptr;
    uint64_t window = 0;
    uint32_t index = 0;
    bool found = false;
    {
        std::lock_guard lock(transportMutex());
        auto& state = transportState();
        const auto iterator = std::find_if(
            state.bindings.begin(), state.bindings.end(),
            [&](const BindingRecord& record) { return record.surface == surface; });
        if (iterator != state.bindings.end()) {
            window = iterator->window;
            index = iterator->index;
            state.bindings.erase(iterator);
            callback = state.indexedUnbind;
            context = state.context;
            found = true;
        }
    }
    if (!found) return 1;
    // Legacy transports have no explicit unbind operation. Their connection
    // lifetime remains the cleanup boundary; indexed transports release now.
    return callback != nullptr ? callback(context, window, index) : 1;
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
