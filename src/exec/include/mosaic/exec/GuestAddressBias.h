/*
 * Mosaic — linear guest/host address transform.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: represents a 64-bit additive address bias. Generated code can apply
 * the same transform with one AArch64 ADD while runtime services can translate
 * host allocations back into stable guest-visible pointers.
 */
#pragma once

#include <cstdint>
#include <cstddef>

#include <mosaic/core/Status.h>

namespace mosaic::exec {

class GuestAddressBias {
public:
    static core::Status create(uint64_t guestAnchor, const void* hostAnchor,
                               GuestAddressBias& out) {
        static_assert(sizeof(uintptr_t) == sizeof(uint64_t),
                      "translated execution currently requires 64-bit pointers");
        if (hostAnchor == nullptr) {
            return core::Status::error(core::StatusCode::InvalidFormat,
                                       "guest address transform has a null host anchor");
        }
        GuestAddressBias result;
        result.additiveBias_ =
            static_cast<uint64_t>(reinterpret_cast<uintptr_t>(hostAnchor)) - guestAnchor;
        out = result;
        return core::Status::ok();
    }

    uint64_t additiveBias() const noexcept { return additiveBias_; }

    uintptr_t hostAddress(uint64_t guestAddress) const noexcept {
        return static_cast<uintptr_t>(guestAddress + additiveBias_);
    }

    uint64_t guestAddress(uintptr_t hostAddress) const noexcept {
        return static_cast<uint64_t>(hostAddress) - additiveBias_;
    }

    template <typename T>
    T* hostPointer(uint64_t guestAddress) const noexcept {
        return reinterpret_cast<T*>(hostAddress(guestAddress));
    }

    template <typename T>
    uint64_t guestPointer(T* hostPointer) const noexcept {
        return guestAddress(reinterpret_cast<uintptr_t>(hostPointer));
    }

private:
    uint64_t additiveBias_ = 0;
};

}  // namespace mosaic::exec
