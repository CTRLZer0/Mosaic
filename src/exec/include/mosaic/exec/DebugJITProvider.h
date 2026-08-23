#pragma once

#include <functional>

#include <mosaic/exec/ExecutionProvider.h>

namespace mosaic::exec {

class DebugJITProvider final : public ExecutionProvider {
public:
    using ActivationHook = std::function<bool(pid_t targetPID)>;

    DebugJITProvider() = default;
    explicit DebugJITProvider(ActivationHook activationHook);

    void setScriptedRegionsEnabled(bool enabled);

    bool isAvailable() override;
    bool prepare() override;
    bool enableForProcess(pid_t targetPID) override;
    JITCapabilities capabilities() override;

private:
    ActivationHook activationHook_;
    bool prepared_ = false;
    bool enabled_ = false;
    bool scriptedRegionsEnabled_ = true;
};

}  // namespace mosaic::exec
