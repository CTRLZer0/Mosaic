#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace mosaic::runtime::detail {

inline bool initializationTraceEnabled() {
    const char* value = std::getenv("MOSAIC_INITIALIZATION_TRACE");
    return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0 &&
           std::strcmp(value, "false") != 0 && std::strcmp(value, "off") != 0;
}

inline std::string initializationTraceToken(std::string_view value) {
    std::string result(value);
    for (char& c : result) {
        const unsigned char byte = static_cast<unsigned char>(c);
        if (byte <= 0x20 || byte == 0x7f) c = '_';
    }
    return result;
}

inline void emitInitializationTrace(std::string_view event,
                                    std::string_view path = {},
                                    std::string_view provider = {},
                                    std::string_view symbol = {},
                                    std::optional<size_t> count = std::nullopt,
                                    std::string_view bundle = {},
                                    std::string_view version = {}) {
    if (!initializationTraceEnabled()) return;
    const std::string safeEvent = initializationTraceToken(event);
    const std::string safePath = initializationTraceToken(path);
    const std::string safeProvider = initializationTraceToken(provider);
    const std::string safeSymbol = initializationTraceToken(symbol);
    const std::string safeBundle = initializationTraceToken(bundle);
    const std::string safeVersion = initializationTraceToken(version);
    std::fprintf(stderr, "[MosaicInit] event=%s", safeEvent.c_str());
    if (!safePath.empty()) std::fprintf(stderr, " path=%s", safePath.c_str());
    if (!safeProvider.empty()) std::fprintf(stderr, " provider=%s", safeProvider.c_str());
    if (!safeSymbol.empty()) std::fprintf(stderr, " symbol=%s", safeSymbol.c_str());
    if (count.has_value()) std::fprintf(stderr, " count=%zu", *count);
    if (!safeBundle.empty()) std::fprintf(stderr, " bundle=%s", safeBundle.c_str());
    if (!safeVersion.empty()) std::fprintf(stderr, " version=%s", safeVersion.c_str());
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

}  // namespace mosaic::runtime::detail
