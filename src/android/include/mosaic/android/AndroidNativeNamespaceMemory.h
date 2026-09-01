/*
 * Mosaic — Android loaded-namespace memory adapter.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Exposes one linked AndroidNativeLoadedNamespace through the generic
 *         AndroidNativeMemoryAccess boundary used by JNI callbacks.
 * Changelog:
 * - 2026-09-01: initial zero-mirror namespace memory adapter.
 */
#pragma once

#include <memory>

#include <mosaic/android/AndroidNativeLoader.h>
#include <mosaic/android/AndroidNativeMemoryAccess.h>

namespace mosaic::android {

class AndroidNativeNamespaceMemory final : public AndroidNativeMemoryAccess {
public:
    static core::Status create(
        std::shared_ptr<AndroidNativeLoadedNamespace> loadedNamespace,
        std::shared_ptr<AndroidNativeNamespaceMemory>& out);

    core::Status read(uint64_t address,
                      std::span<uint8_t> destination) override;
    core::Status write(uint64_t address,
                       std::span<const uint8_t> source) override;
    core::Status readCString(uint64_t address,
                             size_t maximumBytes,
                             std::string& out) override;

    [[nodiscard]] std::shared_ptr<AndroidNativeLoadedNamespace> loadedNamespace() const noexcept {
        return loadedNamespace_;
    }

private:
    explicit AndroidNativeNamespaceMemory(
        std::shared_ptr<AndroidNativeLoadedNamespace> loadedNamespace)
        : loadedNamespace_(std::move(loadedNamespace)) {}

    std::shared_ptr<AndroidNativeLoadedNamespace> loadedNamespace_;
};

}  // namespace mosaic::android
