#pragma once

#include <cstdint>

namespace mosaic::platform {

using ProcessId = std::uint32_t;

ProcessId currentProcessId();

}  // namespace mosaic::platform
