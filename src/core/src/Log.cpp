#include <mosaic/core/Log.h>

#include <array>
#include <iostream>

namespace mosaic::core {

void logMessage(LogLevel level, std::string_view subsystem, std::string_view message) {
    static constexpr std::array<std::string_view, 4> kLevelNames{"debug", "info", "warn", "error"};
    auto index = static_cast<size_t>(level);
    auto& stream = (level == LogLevel::Error) ? std::cerr : std::clog;
    stream << "[mosaic:" << kLevelNames[index] << "] " << subsystem << ": " << message << '\n';
}

}  // namespace mosaic::core
