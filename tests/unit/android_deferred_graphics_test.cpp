/*
 * Mosaic — Android deferred graphics entry point contracts.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Verifies that the generated graphics entry points resolve their provider
 *         on first call and forward every argument unchanged, which is what proves
 *         the signatures derived from the ANGLE headers describe the guest ABI.
 * Changelog:
 * - 2026-09-18: initial deferred graphics contract.
 */
#include <mosaic/android/AndroidDeferredGraphicsABI.h>
#include <mosaic/android/AndroidNativeSymbols.h>

#include <cassert>
#include <string_view>

namespace {

int clearCalls = 0;
unsigned int clearMask = 0;
float clearColor[4] = {};
int configCalls = 0;
int configSize = 0;

void* fakeResolver(const char* symbol) noexcept {
    const std::string_view name(symbol != nullptr ? symbol : "");
    if (name == "glClear") {
        return reinterpret_cast<void*>(+[](unsigned int mask) {
            clearCalls += 1;
            clearMask = mask;
        });
    }
    if (name == "glClearColor") {
        return reinterpret_cast<void*>(+[](float red, float green, float blue, float alpha) {
            clearColor[0] = red;
            clearColor[1] = green;
            clearColor[2] = blue;
            clearColor[3] = alpha;
        });
    }
    if (name == "eglGetConfigs") {
        return reinterpret_cast<void*>(+[](void*, void*, int size, int* count) -> unsigned int {
            configCalls += 1;
            configSize = size;
            if (count != nullptr) *count = 0;
            return 1;
        });
    }
    return nullptr;
}

}  // namespace

int main() {
    using namespace mosaic::android;

    // The deferred surface contains the graphics identities only.
    assert(isAndroidDeferredGraphicsSymbol("glClear"));
    assert(isAndroidDeferredGraphicsSymbol("glDrawElements"));
    assert(isAndroidDeferredGraphicsSymbol("eglGetConfigs"));
    assert(!isAndroidDeferredGraphicsSymbol("memcpy"));
    assert(!isAndroidDeferredGraphicsSymbol("eglInitialize"));

    const auto clear = reinterpret_cast<void (*)(unsigned int)>(
        resolveAndroidDeferredGraphicsSymbol("glClear"));
    assert(clear != nullptr);
    const auto clearColorEntry = reinterpret_cast<void (*)(float, float, float, float)>(
        resolveAndroidDeferredGraphicsSymbol("glClearColor"));
    assert(clearColorEntry != nullptr);

    // The platform resolver serves libGLESv2 through the deferred entry points once
    // no semantic provider claims the name.
    MosaicAndroidPlatformSymbolResolver platformResolver;
    assert(platformResolver.resolve("libGLESv2.so", "glClear") ==
           resolveAndroidDeferredGraphicsSymbol("glClear"));
    assert(platformResolver.resolve("libGLESv2.so", "notAGlEntryPoint") == nullptr);

    setAndroidDeferredGraphicsResolver(&fakeResolver);
    clear(0x4000u);
    assert(clearCalls == 1);
    assert(clearMask == 0x4000u);
    clear(0x0001u);
    assert(clearCalls == 2);
    assert(clearMask == 0x0001u);

    // Floats travel in their own registers, so this is what proves the generated
    // signature describes the guest ABI rather than a guess.
    clearColorEntry(0.25f, 0.5f, 0.75f, 1.0f);
    assert(clearColor[0] == 0.25f && clearColor[1] == 0.5f);
    assert(clearColor[2] == 0.75f && clearColor[3] == 1.0f);

    auto* getConfigs = reinterpret_cast<unsigned int (*)(void*, void*, int, int*)>(
        resolveAndroidDeferredGraphicsSymbol("eglGetConfigs"));
    assert(getConfigs != nullptr);
    int count = -1;
    assert(getConfigs(nullptr, nullptr, 7, &count) == 1);
    assert(configCalls == 1 && configSize == 7 && count == 0);
    return 0;
}
