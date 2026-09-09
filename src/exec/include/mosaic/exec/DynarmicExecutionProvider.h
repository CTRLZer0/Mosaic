#pragma once

#include <mosaic/exec/ExecutionProvider.h>

namespace mosaic::exec {

class DynarmicExecutionProvider final : public ExecutionProvider {
public:
    bool isAvailable() override;
    bool prepare() override;
    bool enableForProcess(platform::ProcessId targetPID) override;
    JITCapabilities capabilities() override;
    platform::ProcessId capabilitiesProcessID() const override { return enabledPID_; }
    ProviderKind kind() const override { return ProviderKind::Arm64DBT; }
    std::string_view name() const override { return "DynarmicA64"; }
    bool isPrepared() const override { return prepared_; }

private:
    bool prepared_ = false;
    platform::ProcessId enabledPID_ = 0;
};

}  // namespace mosaic::exec
