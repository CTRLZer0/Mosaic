/*
 * Mosaic — atomic file publication transaction.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: same-directory temporary-file lifecycle shared by caches, generated
 * artifacts and other producers that must never expose a partial final file.
 */
#pragma once

#include <cstdint>
#include <filesystem>

#include <mosaic/core/Status.h>

namespace mosaic::core {

class AtomicFilePublisher {
public:
    AtomicFilePublisher() = default;
    ~AtomicFilePublisher();

    AtomicFilePublisher(const AtomicFilePublisher&) = delete;
    AtomicFilePublisher& operator=(const AtomicFilePublisher&) = delete;
    AtomicFilePublisher(AtomicFilePublisher&& other) noexcept;
    AtomicFilePublisher& operator=(AtomicFilePublisher&& other) noexcept;

    static Status prepare(const std::filesystem::path& destination,
                          AtomicFilePublisher& out);

    const std::filesystem::path& temporaryPath() const { return temporaryPath_; }
    const std::filesystem::path& destinationPath() const { return destinationPath_; }
    bool isPrepared() const { return !temporaryPath_.empty(); }

    Status commit();
    void abandon() noexcept;

private:
    std::filesystem::path destinationPath_;
    std::filesystem::path parentDirectory_;
    std::filesystem::path stagingDirectory_;
    std::filesystem::path temporaryPath_;
    uint64_t parentIdentityA_ = 0;
    uint64_t parentIdentityB_ = 0;
    uint64_t stagingIdentityA_ = 0;
    uint64_t stagingIdentityB_ = 0;
    uint64_t temporaryIdentityA_ = 0;
    uint64_t temporaryIdentityB_ = 0;
};

}  // namespace mosaic::core
