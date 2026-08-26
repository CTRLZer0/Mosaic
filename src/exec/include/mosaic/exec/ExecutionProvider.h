#pragma once

#include <cstdint>
#include <sys/types.h>

namespace mosaic::exec {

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

    virtual bool isAvailable() = 0;
    virtual bool prepare() = 0;
    virtual bool enableForProcess(pid_t targetPID) = 0;
    virtual JITCapabilities capabilities() = 0;
};

}  // namespace mosaic::exec
