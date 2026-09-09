#pragma once

#include <cstdint>

#include <mosaic/platform/Process.h>

namespace mosaic::exec {

inline constexpr uint32_t kMosaicJITProtocolVersion = 1;

struct MosaicJITRequest {
    uint32_t protocolVersion = kMosaicJITProtocolVersion;
    mosaic::platform::ProcessId targetPID = 0;
    uint64_t requestID = 0;
};

struct MosaicJITResponse {
    uint32_t protocolVersion = kMosaicJITProtocolVersion;
    uint64_t requestID = 0;
    bool success = false;
};

}  // namespace mosaic::exec
