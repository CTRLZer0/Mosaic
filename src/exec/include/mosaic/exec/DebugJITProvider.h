#pragma once

#include <functional>

#include <mosaic/exec/ExecutionProvider.h>

namespace mosaic::exec {

class DebugJITProvider final : public ExecutionProvider {
public:
    using ActivationHandler = std::function<bool(pid_t)>;

    DebugJITProvider() = default;
    explicit DebugJITProvider(ActivationHandler activationHandler);

    bool isAvailable() override;
    bool prepare() override;
    bool enableForProcess(pid_t targetPID) override;
    JITCapabilities capabilities() override;

private:
    ActivationHandler activationHandler_;
    bool prepared_ = false;
    bool enabled_ = false;
};

}  // namespace mosaic::exec
