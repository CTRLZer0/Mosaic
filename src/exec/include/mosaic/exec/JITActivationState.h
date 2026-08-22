#pragma once

namespace mosaic::exec {

enum class JITActivationState {
    Unavailable,
    NeedsPairing,
    NeedsDDI,
    Ready,
    Attaching,
    Enabled,
};

enum class JITActivationError {
    None,
    PairingFailure,
    TunnelUnavailable,
    DDIMountFailure,
    AttachFailure,
    TargetNotDebuggable,
    ProviderFailure,
};

}  // namespace mosaic::exec
