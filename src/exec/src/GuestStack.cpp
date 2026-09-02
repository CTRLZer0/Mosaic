/*
 * Mosaic — guarded guest stack arena.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/exec/GuestStack.h>

#include <cstring>
#include <limits>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>

namespace mosaic::exec {
namespace {

core::Status invalid(const char* message) {
    return core::Status::error(core::StatusCode::InvalidFormat, message);
}

bool addOverflows(size_t left, size_t right) {
    return right > std::numeric_limits<size_t>::max() - left;
}

bool roundUp(size_t value, size_t alignment, size_t& out) {
    if (alignment == 0 || (alignment & (alignment - 1U)) != 0U ||
        addOverflows(value, alignment - 1U)) {
        return false;
    }
    out = (value + alignment - 1U) & ~(alignment - 1U);
    return true;
}

}  // namespace

GuestStack::~GuestStack() {
    release();
}

GuestStack::GuestStack(GuestStack&& other) noexcept
    : mapping_(other.mapping_),
      mappingSize_(other.mappingSize_),
      usableBegin_(other.usableBegin_),
      usableEnd_(other.usableEnd_),
      cursor_(other.cursor_) {
    other.mapping_ = nullptr;
    other.mappingSize_ = 0;
    other.usableBegin_ = nullptr;
    other.usableEnd_ = nullptr;
    other.cursor_ = nullptr;
}

GuestStack& GuestStack::operator=(GuestStack&& other) noexcept {
    if (this == &other) return *this;
    release();
    mapping_ = other.mapping_;
    mappingSize_ = other.mappingSize_;
    usableBegin_ = other.usableBegin_;
    usableEnd_ = other.usableEnd_;
    cursor_ = other.cursor_;
    other.mapping_ = nullptr;
    other.mappingSize_ = 0;
    other.usableBegin_ = nullptr;
    other.usableEnd_ = nullptr;
    other.cursor_ = nullptr;
    return *this;
}

core::Status GuestStack::allocate(size_t usableBytes, GuestStack& out) {
    if (usableBytes == 0) return invalid("guest stack size must be non-zero");
    const long rawPageSize = sysconf(_SC_PAGESIZE);
    if (rawPageSize <= 0) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to determine host page size");
    }
    const size_t pageSize = static_cast<size_t>(rawPageSize);
    size_t roundedUsable = 0;
    if (!roundUp(usableBytes, pageSize, roundedUsable) ||
        roundedUsable > std::numeric_limits<size_t>::max() - pageSize * 2U) {
        return invalid("guest stack mapping size overflows");
    }
    const size_t mappingSize = roundedUsable + pageSize * 2U;
#if defined(MAP_ANON)
    constexpr int anonymousFlag = MAP_ANON;
#else
    constexpr int anonymousFlag = MAP_ANONYMOUS;
#endif
    void* mapping = mmap(nullptr, mappingSize, PROT_NONE,
                         MAP_PRIVATE | anonymousFlag, -1, 0);
    if (mapping == MAP_FAILED) {
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to reserve guarded guest stack");
    }

    auto* usableBegin = static_cast<uint8_t*>(mapping) + pageSize;
    if (mprotect(usableBegin, roundedUsable, PROT_READ | PROT_WRITE) != 0) {
        munmap(mapping, mappingSize);
        return core::Status::error(core::StatusCode::InternalError,
                                   "unable to make guest stack writable");
    }

    GuestStack result;
    result.mapping_ = mapping;
    result.mappingSize_ = mappingSize;
    result.usableBegin_ = usableBegin;
    result.usableEnd_ = usableBegin + roundedUsable;
    result.cursor_ = result.usableEnd_;
    out = std::move(result);
    return core::Status::ok();
}

void GuestStack::reset() noexcept {
    cursor_ = usableEnd_;
}

void GuestStack::release() noexcept {
    if (mapping_ != nullptr) munmap(mapping_, mappingSize_);
    mapping_ = nullptr;
    mappingSize_ = 0;
    usableBegin_ = nullptr;
    usableEnd_ = nullptr;
    cursor_ = nullptr;
}

core::Status GuestStack::alignCursor(size_t alignment) {
    if (cursor_ == nullptr || alignment == 0 || (alignment & (alignment - 1U)) != 0U) {
        return invalid("guest stack alignment is invalid");
    }
    const uintptr_t current = reinterpret_cast<uintptr_t>(cursor_);
    const uintptr_t aligned = current & ~(static_cast<uintptr_t>(alignment) - 1U);
    if (aligned < reinterpret_cast<uintptr_t>(usableBegin_)) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "guest stack exhausted while aligning");
    }
    cursor_ = reinterpret_cast<uint8_t*>(aligned);
    return core::Status::ok();
}

core::Status GuestStack::push(const void* bytes, size_t size, size_t alignment,
                              void*& hostAddress) {
    hostAddress = nullptr;
    if (cursor_ == nullptr || size == 0 || bytes == nullptr || alignment == 0 ||
        (alignment & (alignment - 1U)) != 0U) {
        return invalid("guest stack push arguments are invalid");
    }

    const uintptr_t begin = reinterpret_cast<uintptr_t>(usableBegin_);
    const uintptr_t current = reinterpret_cast<uintptr_t>(cursor_);
    if (current < begin || size > current - begin) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "guest stack exhausted");
    }
    const uintptr_t unaligned = current - size;
    const uintptr_t aligned = unaligned & ~(static_cast<uintptr_t>(alignment) - 1U);
    if (aligned < begin) {
        return core::Status::error(core::StatusCode::Unsupported,
                                   "guest stack exhausted while aligning allocation");
    }

    auto* destination = reinterpret_cast<uint8_t*>(aligned);
    std::memcpy(destination, bytes, size);
    cursor_ = destination;
    hostAddress = destination;
    return core::Status::ok();
}

size_t GuestStack::remaining() const noexcept {
    if (cursor_ == nullptr || usableBegin_ == nullptr || cursor_ < usableBegin_) return 0;
    return static_cast<size_t>(cursor_ - usableBegin_);
}

}  // namespace mosaic::exec
