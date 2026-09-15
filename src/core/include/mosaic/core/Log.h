#pragma once

#include <chrono>
#include <cstdint>
#include <source_location>
#include <string_view>

namespace mosaic::core {

enum class LogLevel : uint8_t {
    Debug = 0,
    Info,
    Warning,
    Error,
    Critical,
};

struct LogRecord {
    LogLevel level = LogLevel::Info;
    std::chrono::system_clock::time_point timestamp{};
    std::string_view subsystem;
    std::string_view message;
    std::source_location source{};
};

using LogSink = void (*)(const LogRecord& record, void* context) noexcept;

const char* logLevelName(LogLevel level) noexcept;
bool shouldLog(LogLevel level) noexcept;
LogLevel minimumLogLevel() noexcept;
void setMinimumLogLevel(LogLevel level) noexcept;

void setLogSink(LogSink sink, void* context = nullptr) noexcept;
void resetLogSink() noexcept;

void logMessage(
    LogLevel level,
    std::string_view subsystem,
    std::string_view message,
    std::source_location source = std::source_location::current()) noexcept;

}  // namespace mosaic::core
