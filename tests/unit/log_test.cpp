#include <mosaic/core/Log.h>

#include <cstdlib>
#include <iostream>
#include <string>

namespace {
void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

struct Capture {
    int calls = 0;
    mosaic::core::LogLevel level = mosaic::core::LogLevel::Debug;
    std::string subsystem;
    std::string message;
    unsigned sourceLine = 0;
};

void captureSink(const mosaic::core::LogRecord& record, void* context) noexcept {
    auto& capture = *static_cast<Capture*>(context);
    ++capture.calls;
    capture.level = record.level;
    capture.subsystem = record.subsystem;
    capture.message = record.message;
    capture.sourceLine = record.source.line();
}

void recursiveSink(const mosaic::core::LogRecord&, void* context) noexcept {
    auto& calls = *static_cast<int*>(context);
    ++calls;
    mosaic::core::logMessage(mosaic::core::LogLevel::Error, "recursive", "suppressed");
}
}  // namespace

int main() {
    using namespace mosaic::core;
    Capture capture;
    setMinimumLogLevel(LogLevel::Info);
    setLogSink(captureSink, &capture);
    logMessage(LogLevel::Debug, "core", "hidden");
    require(capture.calls == 0, "minimum level filters debug logs");

    const unsigned expectedLine = __LINE__ + 1;
    logMessage(LogLevel::Warning, "security", "captured");
    require(capture.calls == 1, "installed sink receives log records");
    require(capture.level == LogLevel::Warning, "sink preserves severity");
    require(capture.subsystem == "security" && capture.message == "captured",
            "sink preserves subsystem and message");
    require(capture.sourceLine == expectedLine, "source location reaches sink");

    int recursiveCalls = 0;
    setLogSink(recursiveSink, &recursiveCalls);
    logMessage(LogLevel::Error, "core", "outer");
    require(recursiveCalls == 1, "recursive sink delivery is suppressed");

    setMinimumLogLevel(static_cast<LogLevel>(255));
    require(minimumLogLevel() == LogLevel::Info, "invalid minimum level fails safe");
    resetLogSink();
    setMinimumLogLevel(LogLevel::Debug);
    std::cout << "central logging contracts passed\n";
    return 0;
}
