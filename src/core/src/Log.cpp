#include <mosaic/core/Log.h>

#include <algorithm>
#include <cstdio>
#include <limits>
#include <mutex>

namespace mosaic::core {
namespace {

struct LoggerState {
    std::mutex mutex;
    LogLevel minimum = LogLevel::Debug;
    LogSink sink = nullptr;
    void* context = nullptr;
};

LoggerState& state() {
    static LoggerState value;
    return value;
}

std::mutex& outputMutex() {
    static std::mutex value;
    return value;
}

bool valid(LogLevel level) noexcept {
    return static_cast<unsigned>(level) <= static_cast<unsigned>(LogLevel::Critical);
}

LogLevel normalize(LogLevel level) noexcept {
    return valid(level) ? level : LogLevel::Error;
}

int printableSize(std::string_view value) noexcept {
    constexpr auto maximum = static_cast<size_t>(std::numeric_limits<int>::max());
    return static_cast<int>(std::min(value.size(), maximum));
}

void defaultSink(const LogRecord& record) noexcept {
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(
        record.timestamp.time_since_epoch()).count();
    std::lock_guard lock(outputMutex());
    std::fprintf(stderr, "[mosaic:%s][%lld] %.*s: %.*s\n",
                 logLevelName(record.level), static_cast<long long>(millis),
                 printableSize(record.subsystem), record.subsystem.data(),
                 printableSize(record.message), record.message.data());
    std::fflush(stderr);
}

struct LogConfiguration {
    LogLevel minimum;
    LogSink sink;
    void* context;
};

LogConfiguration configuration() noexcept {
    auto& logger = state();
    std::lock_guard lock(logger.mutex);
    return {logger.minimum, logger.sink, logger.context};
}

}  // namespace

const char* logLevelName(LogLevel level) noexcept {
    switch (normalize(level)) {
        case LogLevel::Debug: return "debug";
        case LogLevel::Info: return "info";
        case LogLevel::Warning: return "warn";
        case LogLevel::Error: return "error";
        case LogLevel::Critical: return "critical";
    }
    return "error";
}

bool shouldLog(LogLevel level) noexcept {
    const auto config = configuration();
    return static_cast<unsigned>(normalize(level)) >=
           static_cast<unsigned>(config.minimum);
}

LogLevel minimumLogLevel() noexcept {
    return configuration().minimum;
}

void setMinimumLogLevel(LogLevel level) noexcept {
    auto& logger = state();
    std::lock_guard lock(logger.mutex);
    logger.minimum = valid(level) ? level : LogLevel::Info;
}

void setLogSink(LogSink sink, void* context) noexcept {
    auto& logger = state();
    std::lock_guard lock(logger.mutex);
    logger.sink = sink;
    logger.context = sink != nullptr ? context : nullptr;
}

void resetLogSink() noexcept {
    setLogSink(nullptr, nullptr);
}

void logMessage(LogLevel level, std::string_view subsystem, std::string_view message,
                std::source_location source) noexcept {
    const auto config = configuration();
    const auto normalized = normalize(level);
    if (static_cast<unsigned>(normalized) < static_cast<unsigned>(config.minimum)) return;

    thread_local bool delivering = false;
    if (delivering) return;
    delivering = true;
    struct DeliveryScope {
        bool& flag;
        ~DeliveryScope() { flag = false; }
    } deliveryScope{delivering};

    const LogRecord record{
        normalized,
        std::chrono::system_clock::now(),
        subsystem,
        message,
        source,
    };
    if (config.sink != nullptr) {
        config.sink(record, config.context);
    } else {
        defaultSink(record);
    }
}

}  // namespace mosaic::core
