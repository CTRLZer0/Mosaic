#pragma once

#include <mosaic/exec/ExecutionProvider.h>

namespace mosaic::exec {

class NativeJITProvider final : public ExecutionProvider {
public:
    bool isAvailable() override;
    bool prepare() override;
    bool enableForProcess(mosaic::platform::ProcessId targetPID) override;
    JITCapabilities capabilities() override;
    ProviderKind kind() const override { return ProviderKind::Native; }
    std::string_view name() const override { return "Native"; }
    bool isPrepared() const override { return prepared_; }

private:
    bool prepared_ = false;
    bool enabled_ = false;
};

}  // namespace mosaic::exec
