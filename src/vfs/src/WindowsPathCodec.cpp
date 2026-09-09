/*
 * Mosaic — reversible Darwin filename codec for Windows hosts.
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#include <mosaic/vfs/WindowsPathCodec.h>

#include <algorithm>
#include <array>
#include <cctype>

namespace mosaic::vfs {
namespace {

constexpr std::string_view kPrefix = "~m~";

[[nodiscard]] bool forbiddenByte(unsigned char value) noexcept {
    if (value < 0x20u) return true;
    switch (value) {
        case '<': case '>': case ':': case '"':
        case '/': case '\\': case '|': case '?': case '*':
            return true;
        default:
            return false;
    }
}

[[nodiscard]] bool isReservedDosName(std::string_view component) {
    const auto dot = component.find('.');
    auto base = component.substr(0, dot);
    std::string upper(base);
    std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char value) {
        return static_cast<char>(std::toupper(value));
    });
    if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL")
        return true;
    if (upper.size() == 4 &&
        ((upper.starts_with("COM") || upper.starts_with("LPT")) &&
         upper[3] >= '1' && upper[3] <= '9'))
        return true;
    return false;
}

[[nodiscard]] char hexDigit(unsigned value) noexcept {
    return static_cast<char>(value < 10 ? '0' + value : 'A' + (value - 10));
}

[[nodiscard]] int hexValue(char value) noexcept {
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    return -1;
}

} // namespace

bool requiresWindowsFilenameEncoding(std::string_view component) noexcept {
    if (component.empty() || component == "." || component == ".." ||
        component.starts_with(kPrefix) || isReservedDosName(component)) return true;
    if (component.back() == ' ' || component.back() == '.') return true;
    for (const unsigned char value : component)
        if (forbiddenByte(value)) return true;
    return false;
}

std::string encodeDarwinFilenameForWindows(std::string_view component) {
    if (!requiresWindowsFilenameEncoding(component)) return std::string(component);
    std::string encoded;
    encoded.reserve(kPrefix.size() + component.size() * 3);
    encoded.append(kPrefix);
    for (const unsigned char value : component) {
        encoded.push_back('%');
        encoded.push_back(hexDigit(value >> 4u));
        encoded.push_back(hexDigit(value & 0x0fu));
    }
    return encoded;
}

std::optional<std::string> decodeWindowsFilenameForDarwin(std::string_view component) {
    if (!component.starts_with(kPrefix)) return std::string(component);
    const auto payload = component.substr(kPrefix.size());
    if (payload.empty() || payload.size() % 3 != 0) return std::nullopt;
    std::string decoded;
    decoded.reserve(payload.size() / 3);
    for (std::size_t index = 0; index < payload.size(); index += 3) {
        if (payload[index] != '%') return std::nullopt;
        const int high = hexValue(payload[index + 1]);
        const int low = hexValue(payload[index + 2]);
        if (high < 0 || low < 0) return std::nullopt;
        const auto value = static_cast<unsigned char>((high << 4) | low);
        if (value == 0) return std::nullopt;
        decoded.push_back(static_cast<char>(value));
    }
    return decoded;
}

std::optional<std::string> encodeDarwinRelativePathForWindows(std::string_view path) {
    if (path.empty() || path.front() == '/') return std::nullopt;
    std::string result;
    std::size_t begin = 0;
    while (begin <= path.size()) {
        const auto end = path.find('/', begin);
        const auto part = path.substr(begin,
            end == std::string_view::npos ? path.size() - begin : end - begin);
        if (!result.empty()) result.push_back('/');
        if (part.empty() || part == "." || part == "..") result.append(part);
        else result.append(encodeDarwinFilenameForWindows(part));
        if (end == std::string_view::npos) break;
        begin = end + 1;
    }
    return result;
}

} // namespace mosaic::vfs
