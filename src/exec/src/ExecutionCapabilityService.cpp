// Mosaic — process-scoped execution capability diagnostics.
// SPDX-License-Identifier: AGPL-3.0-only
#include <mosaic/exec/ExecutionCapabilityService.h>

#include <mosaic/platform/Process.h>

namespace mosaic::exec {

ProcessExecutionCapabilities ExecutionCapabilityService::observeCurrentProcess() const {
    ProcessExecutionCapabilities result;
    result.processID = mosaic::platform::currentProcessId();
    result.providers = registry_.snapshots();
    for (const auto& provider : result.providers) {
        if (!provider.available || !provider.prepared || !provider.capabilities.jitEnabled)
            continue;
        if (provider.capabilitiesPID == result.processID) {
            result.jitState = ObservedJITState::Ready;
            break;
        }
        if (provider.capabilitiesPID == 0)
            result.jitState = ObservedJITState::Unverified;
    }
    return result;
}

}  // namespace mosaic::exec
