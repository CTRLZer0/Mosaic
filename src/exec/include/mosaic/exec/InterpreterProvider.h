#pragma once

#include <mosaic/exec/ExecutionProvider.h>

namespace mosaic::exec {

class InterpreterProvider final : public ExecutionProvider {
public:
    bool isAvailable() override;
    bool prepare() override;
    bool enableForProcess(pid_t targetPID) override;
    JITCapabilities capabilities() override;
};

}  // namespace mosaic::exec
