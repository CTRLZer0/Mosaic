/*
 * Mosaic — atomic file publication transaction.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/core/AtomicFile.h>

#include <atomic>
#include <chrono>
#include <fstream>
#include <string>
#include <utility>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#endif

namespace mosaic::core {
namespace {

Status failure(const char* message) {
    return Status::error(StatusCode::InternalError, message);
}

uint64_t processToken() {
#if defined(__unix__) || defined(__APPLE__)
    return static_cast<uint64_t>(getpid());
#else
    return 0;
#endif
}

}  // namespace

AtomicFilePublisher::~AtomicFilePublisher() {
    abandon();
}

AtomicFilePublisher::AtomicFilePublisher(AtomicFilePublisher&& other) noexcept
    : destinationPath_(std::move(other.destinationPath_)),
      temporaryPath_(std::move(other.temporaryPath_)) {
    other.destinationPath_.clear();
    other.temporaryPath_.clear();
}

AtomicFilePublisher& AtomicFilePublisher::operator=(AtomicFilePublisher&& other) noexcept {
    if (this == &other) return *this;
    abandon();
    destinationPath_ = std::move(other.destinationPath_);
    temporaryPath_ = std::move(other.temporaryPath_);
    other.destinationPath_.clear();
    other.temporaryPath_.clear();
    return *this;
}

Status AtomicFilePublisher::prepare(const std::filesystem::path& destination,
                                    AtomicFilePublisher& out) {
    if (destination.empty() || destination.filename().empty()) {
        return Status::error(StatusCode::InvalidFormat,
                             "atomic file destination is empty");
    }

    std::error_code error;
    if (!destination.parent_path().empty()) {
        std::filesystem::create_directories(destination.parent_path(), error);
        if (error) return failure("unable to create atomic file destination directory");
    }

    static std::atomic<uint64_t> sequence{0};
    const uint64_t counter = sequence.fetch_add(1, std::memory_order_relaxed);
    const auto ticks = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path temporary = destination.string() + "." +
        std::to_string(processToken()) + "." +
        std::to_string(static_cast<long long>(ticks)) + "." +
        std::to_string(counter) + ".tmp";

    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) return failure("unable to create atomic temporary file");
    }

    AtomicFilePublisher publisher;
    publisher.destinationPath_ = destination;
    publisher.temporaryPath_ = temporary;
    out = std::move(publisher);
    return Status::ok();
}

Status AtomicFilePublisher::commit() {
    if (!isPrepared()) {
        return Status::error(StatusCode::InvalidFormat,
                             "atomic file publisher is not prepared");
    }
    std::error_code error;
    std::filesystem::rename(temporaryPath_, destinationPath_, error);
    if (error) return failure("unable to publish atomic file");
    temporaryPath_.clear();
    destinationPath_.clear();
    return Status::ok();
}

void AtomicFilePublisher::abandon() noexcept {
    if (!temporaryPath_.empty()) {
        std::error_code ignored;
        std::filesystem::remove(temporaryPath_, ignored);
    }
    temporaryPath_.clear();
    destinationPath_.clear();
}

}  // namespace mosaic::core
