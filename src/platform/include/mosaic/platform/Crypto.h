#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace mosaic::platform {

using SHA1Digest = std::array<uint8_t, 20>;
using SHA256Digest = std::array<uint8_t, 32>;

SHA1Digest sha1(std::span<const uint8_t> bytes);
SHA256Digest sha256(std::span<const uint8_t> bytes);
std::string sha256Hex(std::span<const uint8_t> bytes);

} // namespace mosaic::platform
