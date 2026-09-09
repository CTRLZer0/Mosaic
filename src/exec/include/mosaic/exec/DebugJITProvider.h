#pragma once

#include <functional>

#include <mosaic/exec/ExecutionProvider.h>

namespace mosaic::exec {

class DebugJITProvider final : public ExecutionProvider {
public:
    using ActivationHook = std::function<bool(mosaic::platform::ProcessId targetPID)>;

    DebugJITProvider() = default;
    explicit DebugJITProvider(ActivationHook activationHook);

    void setScriptedRegionsEnabled(bool enabled);

    bool isAvailable() override;
    bool prepare() override;
    bool enableForProcess(mosaic::platform::ProcessId targetPID) override;
    JITCapabilities capabilities() override;
    ProviderKind kind() const override { return ProviderKind::DebugJIT; }
    std::string_view name() const override { return "Debug JIT"; }
    bool isPrepared() const override { return prepared_; }

private:
    ActivationHook activationHook_;
    bool prepared_ = false;
    bool enabled_ = false;
    bool scriptedRegionsEnabled_ = true;
};

}  // namespace mosaic::exec
