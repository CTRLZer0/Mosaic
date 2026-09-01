#pragma once

#include <string_view>

namespace mosaic::core {

enum class LogLevel {
    Debug,
    Info,
    Warning,
    Error,
};

void logMessage(LogLevel level, std::string_view subsystem, std::string_view message);

}  // namespace mosaic::core
