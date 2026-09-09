#pragma once

#include <cstdint>
#include <string_view>

#include <mosaic/platform/Process.h>

namespace mosaic::exec {

enum class ProviderKind {
    Unknown,
    Native,
    Arm64DBT,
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

    virtual ProviderKind kind() const { return ProviderKind::Unknown; }
    virtual std::string_view name() const { return "unknown"; }
    virtual bool isPrepared() const { return false; }

    virtual mosaic::platform::ProcessId capabilitiesProcessID() const { return 0; }

    virtual bool isAvailable() = 0;
    virtual bool prepare() = 0;
    virtual bool enableForProcess(mosaic::platform::ProcessId targetPID) = 0;
    virtual JITCapabilities capabilities() = 0;
};

}  // namespace mosaic::exec
