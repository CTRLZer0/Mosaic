// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/exec/ExecutionCapabilityService.h>
#include <mosaic/platform/Process.h>

#include <cstdlib>
#include <iostream>
#include <unistd.h>

using namespace mosaic::exec;

namespace {
class ReportedProvider final : public ExecutionProvider {
public:
    bool available = true;
    bool prepared = true;
    bool enabled = true;
    mosaic::platform::ProcessId pid = 0;
    ProviderKind providerKind = ProviderKind::Native;
    bool isAvailable() override { return available; }
    bool isPrepared() const override { return prepared; }
    bool prepare() override { std::abort(); }
    bool enableForProcess(mosaic::platform::ProcessId) override { std::abort(); }
    ProviderKind kind() const override { return providerKind; }
    mosaic::platform::ProcessId capabilitiesProcessID() const override { return pid; }
    JITCapabilities capabilities() override {
        JITCapabilities result;
        result.jitEnabled = enabled;
        return result;
    }
};

void require(bool value, const char* message) {
    if (!value) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}
}

int main() {
    ProviderRegistry registry;
    ExecutionCapabilityService service(registry);
    auto observed = service.observeCurrentProcess();
    require(observed.processID == mosaic::platform::currentProcessId(), "identity is the observing process");
    require(observed.jitState == ObservedJITState::Unavailable, "empty registry");
    auto provider = std::make_shared<ReportedProvider>();
    registry.registerProvider(provider);
    require(service.observeCurrentProcess().jitState == ObservedJITState::Unverified,
            "unscoped JIT must not be treated as local JIT");
    provider->pid = mosaic::platform::currentProcessId() == 1 ? 2 : 1;
    require(service.observeCurrentProcess().jitState == ObservedJITState::Unavailable,
            "another process cannot lend its capability");
    provider->pid = mosaic::platform::currentProcessId();
    require(service.observeCurrentProcess().jitState == ObservedJITState::Ready,
            "enabled prepared provider reports local JIT");
    provider->prepared = false;
    require(service.observeCurrentProcess().jitState == ObservedJITState::Unavailable,
            "unprepared provider is not ready");
    provider->prepared = true;
    provider->available = false;
    require(service.observeCurrentProcess().jitState == ObservedJITState::Unavailable,
            "unavailable provider is not ready");
    provider->available = true;
    provider->enabled = false;
    require(service.observeCurrentProcess().jitState == ObservedJITState::Unavailable,
            "disabled provider is not ready");
    provider->enabled = true;
    auto unscoped = std::make_shared<ReportedProvider>();
    unscoped->providerKind = ProviderKind::DebugJIT;
    registry.registerProvider(unscoped);
    require(service.observeCurrentProcess().jitState == ObservedJITState::Ready,
            "unverified report does not mask a ready provider");
    provider->pid = 0;
    unscoped->pid = mosaic::platform::currentProcessId();
    require(service.observeCurrentProcess().jitState == ObservedJITState::Ready,
            "local evidence wins regardless of registration order");
    std::cout << "Execution capability contracts passed\n";
}
