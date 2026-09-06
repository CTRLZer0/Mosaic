#pragma once

#include <cstdint>
#include <string_view>
#include <sys/types.h>

namespace mosaic::exec {

enum class ProviderKind {
    Unknown,
    Native,
    AOT,
    DebugJIT,
    JailbreakJIT,
    Interpreter,
};

struct JITCapabilities {
    bool jitEnabled = false;
    bool supportsPIDAttach = false;
    bool scriptedRegions = false;
    bool fileBackedExec = false;
    uint64_t maxTranslatedCodeCacheBytes = 0;
};

class ExecutionProvider {
public:
    virtual ~ExecutionProvider() = default;

    /// Descriptive metadata used by the planner; execution providers remain
    /// interchangeable behind the existing lifecycle methods.
    virtual ProviderKind kind() const { return ProviderKind::Unknown; }
    virtual std::string_view name() const { return "unknown"; }
    virtual bool isPrepared() const { return false; }

    /// PID to which reported execution capabilities apply. Zero means the
    /// provider has not supplied process-scoped evidence, not the caller PID.
    virtual pid_t capabilitiesProcessID() const { return 0; }

    virtual bool isAvailable() = 0;
    virtual bool prepare() = 0;
    virtual bool enableForProcess(pid_t targetPID) = 0;
    virtual JITCapabilities capabilities() = 0;
};

}  // namespace mosaic::exec
