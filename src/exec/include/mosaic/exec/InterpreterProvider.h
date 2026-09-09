#pragma once

#include <mosaic/exec/ExecutionProvider.h>

namespace mosaic::exec {

class InterpreterProvider final : public ExecutionProvider {
public:
    bool isAvailable() override;
    bool prepare() override;
    bool enableForProcess(mosaic::platform::ProcessId targetPID) override;
    JITCapabilities capabilities() override;
    ProviderKind kind() const override { return ProviderKind::Interpreter; }
    std::string_view name() const override { return "Interpreter"; }
    bool isPrepared() const override { return true; }
};

}  // namespace mosaic::exec
