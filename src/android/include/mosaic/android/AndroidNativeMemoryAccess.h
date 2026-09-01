/*
 * Mosaic — Android native guest-memory access boundary.
 * Copyright (C) 2026 seregonwar and Mosaic contributors.
 * License: GNU Affero General Public License v3.0
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Module: Abstracts stack/heap/image reads and writes needed by JNI callbacks
 *         without assuming direct host dereference of guest pointer values.
 * Changelog:
 * - 2026-09-01: initial execution-backend memory contract.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include <mosaic/core/Status.h>

namespace mosaic::android {

class AndroidNativeMemoryAccess {
public:
    virtual ~AndroidNativeMemoryAccess() = default;

    virtual core::Status read(uint64_t address,
                              std::span<uint8_t> destination) = 0;
    virtual core::Status write(uint64_t address,
                               std::span<const uint8_t> source) = 0;

    virtual core::Status readCString(uint64_t address,
                                     size_t maximumBytes,
                                     std::string& out) {
        out.clear();
        if (address == 0 || maximumBytes == 0) {
            return core::Status::error(core::StatusCode::InvalidArgument,
                                       "Android guest C string pointer/bound is invalid");
        }
        for (size_t index = 0; index < maximumBytes; ++index) {
            if (address > UINT64_MAX - index) {
                return core::Status::error(core::StatusCode::InvalidFormat,
                                           "Android guest C string address overflows");
            }
            uint8_t byte = 0;
            auto status = read(address + index, std::span<uint8_t>(&byte, 1));
            if (!status) {
                out.clear();
                return status;
            }
            if (byte == 0) return core::Status::ok();
            out.push_back(static_cast<char>(byte));
        }
        out.clear();
        return core::Status::error(core::StatusCode::ResourceExhausted,
                                   "Android guest C string exceeds configured bound");
    }
};

}  // namespace mosaic::android
