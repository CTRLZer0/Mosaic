/*
 * Mosaic — guarded guest stack arena.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: downward-growing writable stack storage with inaccessible guard pages.
 * It owns host memory only; guest virtual-address policy is supplied separately.
 */
#pragma once

#include <cstddef>
#include <cstdint>

#include <mosaic/core/Status.h>

namespace mosaic::exec {

class GuestStack {
public:
    GuestStack() = default;
    ~GuestStack();

    GuestStack(const GuestStack&) = delete;
    GuestStack& operator=(const GuestStack&) = delete;
    GuestStack(GuestStack&& other) noexcept;
    GuestStack& operator=(GuestStack&& other) noexcept;

    static core::Status allocate(size_t usableBytes, GuestStack& out);

    void reset() noexcept;
    void release() noexcept;

    core::Status alignCursor(size_t alignment);
    core::Status push(const void* bytes, size_t size, size_t alignment,
                      void*& hostAddress);

    uint8_t* usableBegin() const noexcept { return usableBegin_; }
    uint8_t* usableEnd() const noexcept { return usableEnd_; }
    uint8_t* cursor() const noexcept { return cursor_; }
    size_t remaining() const noexcept;

private:
    void* mapping_ = nullptr;
    size_t mappingSize_ = 0;
    uint8_t* usableBegin_ = nullptr;
    uint8_t* usableEnd_ = nullptr;
    uint8_t* cursor_ = nullptr;
};

}  // namespace mosaic::exec
