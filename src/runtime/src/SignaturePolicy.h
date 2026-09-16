#pragma once

#include <mosaic/core/Status.h>

namespace mosaic::runtime::detail {

inline bool mayBypassUnverifiedSignatureFailure(
    bool allowUnverifiedSignatures, core::StatusCode code) noexcept {
    // Compatibility/import modes may tolerate a signature that cannot be
    // evaluated on this host, but never a signature whose authenticated bytes
    // were checked and proven to be different.
    return allowUnverifiedSignatures && code == core::StatusCode::Unsupported;
}

}  // namespace mosaic::runtime::detail
