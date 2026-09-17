// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include <cstddef>

#include <mosaic/process/CommandLimits.h>

namespace mosaic::runtime::detail {

inline constexpr size_t kDefaultPThreadStackBytes = 8U * 1024U * 1024U;
inline constexpr size_t kMaximumPThreadStackBytes = 64U * 1024U * 1024U;
inline constexpr size_t kMaximumPThreadRecords = MOSAIC_COMMAND_MAX_VECTOR_ENTRIES;
inline constexpr size_t kMaximumPThreadAttributes = MOSAIC_COMMAND_MAX_VECTOR_ENTRIES;

}  // namespace mosaic::runtime::detail
